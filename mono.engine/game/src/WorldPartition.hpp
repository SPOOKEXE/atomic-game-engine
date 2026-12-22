#pragma once

// The `<Partition>` block of a world document: the mark that its baked cells
// were left out, and what the rest of the world refers to inside them.

#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>
#include <engine/game/CellBake.hpp>
#include <engine/game/Game.hpp>
#include <engine/game/Xml.hpp>

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace engine::game {

	inline constexpr std::string_view PARTITION = "Partition";

	// References held outside `omitted` subtrees to anything inside them. In
	// `Game.cpp`, beside the writer that decides what a reference is.
	std::vector<InstanceDocumentExternalReference>
	ReferencesLeaving(ecs::Store &store, const std::unordered_set<uint64_t> &omitted);

	// The subtree roots a partitioned document leaves out: every member of a
	// baked cell.
	std::unordered_set<uint64_t> BakedCellRoots(ecs::Store &store);

	// Writes the block.
	//
	// @param references What left the document, by document-local holder.
	void WritePartition(
		XmlWriter &writer,
		const ecs::Store &store,
		const std::vector<InstanceDocumentExternalReference> &references,
		const std::unordered_map<uint64_t, uint32_t> &items
	);

	// Reads the block into `CellPartition`.
	bool ReadPartition(
		const XmlDocument &document,
		const XmlElement &element,
		ecs::Store &store,
		const std::unordered_map<uint32_t, ecs::Entity> &items,
		std::string &error
	);
}
