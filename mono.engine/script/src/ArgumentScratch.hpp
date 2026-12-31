#pragma once

#include <engine/ecs/Attributes.hpp>

namespace engine::script {
	// Where a method reads one argument or answer of any type.
	//
	// An `AttributeValue` carries every field, the two sequences among them, so
	// building one per call cost more than the read it carried. A method takes
	// what it needs before it calls anything else that reads an argument, and
	// sets or checks `Type` before use.
	//
	// @tier L9 · shared
	inline ecs::AttributeValue &ArgumentScratch() {
		thread_local ecs::AttributeValue scratch;
		return scratch;
	}
}
