#include <engine/spatial/CollisionGroups.hpp>

#include <algorithm>

namespace engine::spatial {

	CollisionGroups::CollisionGroups() {
		Matrix.fill(LayerMask::All());
		Groups[0] = core::Name(DEFAULT);
	}

	std::optional<CollisionGroups> CollisionGroups::Restore(
		std::span<const core::Name, LayerMask::LAYER_COUNT> groups,
		std::span<const LayerMask, LayerMask::LAYER_COUNT> matrix
	) {
		if (groups[0] != core::Name(DEFAULT)) return std::nullopt;
		for (uint32_t row = 0; row < groups.size(); row++) {
			for (uint32_t column = 0; column < row; column++) {
				if (groups[row].IsValid() && groups[row] == groups[column]) return std::nullopt;
				if (matrix[row].Overlaps(LayerMask::Only(column)) !=
					matrix[column].Overlaps(LayerMask::Only(row)))
					return std::nullopt;
			}
			if (!groups[row].IsValid() && matrix[row] != LayerMask::All()) return std::nullopt;
		}
		CollisionGroups restored;
		std::copy(groups.begin(), groups.end(), restored.Groups.begin());
		std::copy(matrix.begin(), matrix.end(), restored.Matrix.begin());
		return restored;
	}

	uint32_t CollisionGroups::Register(core::Name name) {
		if (!name.IsValid()) return NO_GROUP;
		if (const uint32_t existing = IndexOf(name); existing != NO_GROUP) return existing;

		const auto free =
			std::find_if(Groups.begin(), Groups.end(), [](core::Name slot) { return !slot.IsValid(); });
		if (free == Groups.end()) return NO_GROUP;
		*free = name;
		return static_cast<uint32_t>(free - Groups.begin());
	}

	uint32_t CollisionGroups::IndexOf(core::Name name) const {
		if (!name.IsValid()) return NO_GROUP;
		return static_cast<uint32_t>(std::find(Groups.begin(), Groups.end(), name) - Groups.begin());
	}

	core::Name CollisionGroups::NameOf(uint32_t index) const {
		return index < Groups.size() ? Groups[index] : core::Name{};
	}

	bool CollisionGroups::Remove(core::Name name) {
		const uint32_t index = IndexOf(name);
		if (index == 0 || index == NO_GROUP) return false;

		const LayerMask bit = LayerMask::Only(index);
		for (LayerMask &row : Matrix)
			row = LayerMask(row.Bits | bit.Bits);
		Matrix[index] = LayerMask::All();
		Groups[index] = core::Name{};
		return true;
	}

	bool CollisionGroups::Rename(core::Name from, core::Name to) {
		const uint32_t index = IndexOf(from);
		if (index == 0 || index == NO_GROUP || !to.IsValid() || IndexOf(to) != NO_GROUP) return false;
		Groups[index] = to;
		return true;
	}

	bool CollisionGroups::SetCollidable(core::Name first, core::Name second, bool collidable) {
		const uint32_t left = IndexOf(first);
		const uint32_t right = IndexOf(second);
		if (left == NO_GROUP || right == NO_GROUP) return false;

		const auto write = [&](uint32_t row, uint32_t column) {
			const uint32_t bit = LayerMask::Only(column).Bits;
			Matrix[row] = LayerMask(collidable ? Matrix[row].Bits | bit : Matrix[row].Bits & ~bit);
		};
		write(left, right);
		write(right, left);
		return true;
	}

	bool CollisionGroups::Collidable(core::Name first, core::Name second) const {
		const uint32_t left = IndexOf(first);
		const uint32_t right = IndexOf(second);
		return left != NO_GROUP && right != NO_GROUP && Matrix[left].Overlaps(LayerMask::Only(right));
	}

	LayerMask CollisionGroups::MaskFor(uint32_t index) const {
		return index < Matrix.size() ? Matrix[index] : LayerMask::All();
	}

	std::vector<core::Name> CollisionGroups::Names() const {
		std::vector<core::Name> names;
		for (const core::Name group : Groups)
			if (group.IsValid()) names.push_back(group);
		return names;
	}

	uint32_t CollisionGroups::Count() const {
		return static_cast<uint32_t>(std::count_if(Groups.begin(), Groups.end(), [](core::Name slot) {
			return slot.IsValid();
		}));
	}
}
