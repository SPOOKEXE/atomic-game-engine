#pragma once

// The `<Physics>` block of a world document: collision groups, which pairs
// meet, surfaces and contact rules.
//
// A world that configured none of them writes no block. A row a build cannot
// read is skipped with a warning and the rest of the world loads, because the
// parts are worth more than the row.

#include <engine/ecs/StoreFwd.hpp>
#include <engine/game/Xml.hpp>

#include <string_view>

namespace engine::game {

	inline constexpr std::string_view PHYSICS_DOCUMENT = "Physics";

	void WritePhysicsDocument(XmlWriter &writer, const ecs::Store &store);

	void ReadPhysicsDocument(const XmlDocument &document, const XmlElement &element, ecs::Store &store);
}
