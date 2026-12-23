#pragma once

// `RaycastParams` and the world queries on `workspace`, once for both VMs.
//
// @tier L9 · shared

#include <engine/core/Name.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/physics/QueryParams.hpp>
#include <engine/script/Codec.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::ecs {
	class Store;
}
namespace engine::physics {
	struct ColliderHit;
}

namespace engine::script {
	struct ServiceMethod;

	// What a script's `RaycastParams` holds. Each VM owns the value and asks
	// `ReadQueryField` and `WriteQueryField` about its members.
	struct RaycastParams {
		// The group to ask as. Invalid asks as a part that meets everything.
		core::Name Group{};

		// The most an overlap or a cast reports, at most
		// `physics::MAXIMUM_QUERY_RESULTS`.
		uint32_t MaxParts = 1024;

		// The instances of `FilterDescendantsInstances`, as written. Their
		// descendants are found when a query runs.
		std::vector<ecs::Entity> Filtered;

		// Whether `Filtered` names the only parts to find instead of the ones
		// to pass through.
		bool Including = false;

		physics::QueryTriggers Triggers = physics::QueryTriggers::Include;
		physics::QueryPurpose Purpose = physics::QueryPurpose::Any;

		// Whether the last query asked with this had more to report.
		bool Truncated = false;
	};

	// The members a script reads and writes besides
	// `FilterDescendantsInstances`, which holds instances and so goes through
	// each VM's own array of them.
	inline constexpr const char *QUERY_FIELDS[] = {
		"CollisionGroup", "MaxParts", "FilterType", "Triggers", "Purpose", "Truncated"
	};
	inline constexpr const char *QUERY_FILTER_FIELD = "FilterDescendantsInstances";

	// One member's value, or nil for a name that is not one.
	ScriptValue ReadQueryField(const RaycastParams &params, std::string_view field);

	// Writes one member. Empty on success, otherwise why it was refused.
	std::string WriteQueryField(
		const ecs::Store &store, RaycastParams &params, std::string_view field, const ScriptValue &value
	);

	// One result of a cast, as both VMs build it.
	struct ScriptHit {
		// Null for a miss.
		ecs::Entity Instance;
		core::Vector3 Position;
		core::Vector3 Normal;
		double Distance = 0.0;
		std::string_view Material;
		bool StartsInside = false;
	};

	// The most rays, casts or overlaps one batch call takes.
	inline constexpr size_t MAXIMUM_SCRIPT_BATCH = 4096;

	// The most instances one batch of overlaps may ask for between them.
	inline constexpr size_t MAXIMUM_SCRIPT_BATCH_PARTS = 65536;

	// What a script is told about a hit. No hit is one with no instance.
	ScriptHit ReportedHit(const ecs::Store &store, const std::optional<physics::ColliderHit> &hit);

	// The queries installed on `workspace` in both VMs.
	std::span<const ServiceMethod> WorkspaceQueryMethods();
}
