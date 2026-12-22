#pragma once

// `game` as a script holds it: the `DataModel` above a world's services.
//
// `game` is no entity. Scripts get `DATA_MODEL`, a handle no store hands out,
// and the instance functions in `InstanceShim.hpp` and `ScriptMethods.cpp` know
// it, so a script that climbs `Parent` to the top may keep calling what it calls
// on any instance. Anything else treats it as a destroyed instance.
//
// @tier L9 · shared

#include <engine/core/Name.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>

#include <cstdint>
#include <string_view>
#include <vector>

namespace engine::script {

	// `game`. The low half is `ecs::SparseSet::NO_INDEX`, the one index a store
	// never uses.
	inline constexpr ecs::Entity DATA_MODEL{0x1'FFFF'FFFFull};

	// What `game.Name` and `game.ClassName` answer.
	inline constexpr const char *DATA_MODEL_NAME = "Game";
	inline constexpr const char *DATA_MODEL_CLASS = "DataModel";

	// Whether `game:IsA(className)`.
	bool DataModelIsA(std::string_view className);

	// Whether an instance is a service or below one, which is what a script asks
	// with `IsDescendantOf(game)`. False for `game` itself.
	bool UnderDataModel(const ecs::Store &store, ecs::Entity instance);

	// `Store::IsDescendantOf`, with either side allowed to be `game`.
	bool IsScriptDescendantOf(const ecs::Store &store, ecs::Entity instance, ecs::Entity ancestor);

	// The attributes a script put on `game`, a resource of the world.
	//
	// A side's own, as on Roblox: a client is not sent the server's.
	struct DataModelAttributes {
		// One attribute, by name.
		struct Entry {
			core::Name Name;

			// `Opaque` for one taken away, whose revision a listener still reads.
			ecs::AttributeValue Value;
			uint64_t Revision = 0;
		};

		std::vector<Entry> Entries;
		uint64_t Revision = 0;
	};

	void RegisterDataModelComponents();

	// The `ecs` functions of the same names, with `instance` allowed to be `game`.
	bool ReadScriptAttribute(
		const ecs::Store &store, ecs::Entity instance, core::Name name, ecs::AttributeValue &out
	);
	bool WriteScriptAttribute(
		ecs::Store &store, ecs::Entity instance, core::Name name, const ecs::AttributeValue &value
	);
	std::vector<core::Name> ScriptAttributeNames(const ecs::Store &store, ecs::Entity instance);
	uint64_t ScriptAttributeRevision(const ecs::Store &store, ecs::Entity instance, core::Name name);

	// Moves whenever any attribute of `game` does.
	uint64_t DataModelAttributesRevision(const ecs::Store &store);
}
