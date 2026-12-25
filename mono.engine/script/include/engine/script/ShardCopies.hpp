#pragma once

// What a server script may do to an instance that another shard of its world owns.
//
// Near a border a shard holds copies of what is next door. A script reads one like any
// other instance. Writing one would last until its owner sent the next, so it raises,
// as a client's write to the server's instance does.
//
// @tier L9 · shared

#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>

#include <string>
#include <string_view>

namespace engine::script {
	class ScriptCall;

	// Why a script may not write `instance`, for an error message.
	//
	// @return Empty for what this world owns, which is everything in a world that is not
	//         split.
	std::string ShardCopyRefusal(const ecs::Store &store, ecs::Entity instance);

	// The same for calling a method on it. Methods that only read are allowed.
	std::string ShardCopyRefusal(const ecs::Store &store, ecs::Entity instance, std::string_view method);

	// Raises in a shard that is not the home one, for a table the whole world shares.
	//
	// @param what Its name and a verb, such as "collision groups are".
	void RaiseUnlessHome(ScriptCall &call, std::string_view what);
}
