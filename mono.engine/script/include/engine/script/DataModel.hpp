#pragma once

// What `game` answers beside `GetService`: the tree above the services.
//
// `game` is no entity, so these are service methods over the world's roots. A
// service reads `game` as its `Parent`, and a script that climbs parents needs
// the usual lookups to answer there.
//
// @tier L9 · shared

#include <span>

namespace engine::script {
	struct ServiceMethod;

	// What `game.Name` and `game.ClassName` answer.
	inline constexpr const char *DATA_MODEL_NAME = "Game";
	inline constexpr const char *DATA_MODEL_CLASS = "DataModel";

	// `IsA`, `GetChildren`, `FindFirstChild`, `FindFirstChildOfClass` and
	// `FindFirstChildWhichIsA`, whose children are the world's services.
	std::span<const ServiceMethod> DataModelMethods();
}
