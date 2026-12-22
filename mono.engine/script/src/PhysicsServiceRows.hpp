#pragma once

// The `PhysicsService` methods that live outside `PhysicsService.cpp`.
//
// @tier L9 · shared

#include <engine/script/ScriptCall.hpp>

#include <span>

namespace engine::script {
	// Surfaces, contact rules, excluded pairs and what a part asks to hear.
	std::span<const ServiceMethod> PhysicsContactMethods();
}
