#pragma once

// Draw rows carried between worlds: a transfer eye's retained body, encoded by
// the source world and appended to the destination's draw list.

#include <engine/render/portal/PortalGeometry.hpp>
#include <engine/scene/DrawInstance.hpp>

#include <string_view>

namespace engine::ecs {
	class Store;
}
namespace engine::render {
	// Primary-eye row selection produced while importing portal geometry.
	struct PortalDrawSelection {
		// Player identity used to find copied body rows.
		std::string_view Player;
		// Indices into the appended destination draw list, for its primary eye only.
		std::vector<uint32_t> Hidden;
		// Number of imported rows added to the destination list.
		size_t Appended = 0;
		// Number of native body rows replaced by imported copies.
		size_t Replaced = 0;
	};
	// Converts available source identities to names and compacts referenced
	// skin ranges.
	// Retired rows retain their picture; held roots can still identify their owner.
	bool EncodePortalDraws(
		ecs::Store &source,
		std::span<const scene::DrawInstance> rows,
		std::span<const core::CFrame> joints,
		std::vector<std::byte> &out,
		std::string &error
	);
	// Validates the entire payload before appending. Request-local draw rows have
	// no destination ECS identity. No source tag bits or surface slots are imported.
	// A successful append replaces selection.Hidden with indices of matching rows;
	// failures leave all destination outputs unchanged.
	// With a destination store, incoming player copies replace that store's native
	// body rows before appending. Other worlds' coincident handles remain untouched.
	bool AppendPortalDraws(
		std::span<const std::byte> bytes,
		core::Name sourceWorld,
		std::vector<scene::DrawInstance> &rows,
		std::vector<core::CFrame> &joints,
		std::string &error,
		PortalDrawSelection *selection = nullptr,
		const ecs::Store *destination = nullptr
	);
}
