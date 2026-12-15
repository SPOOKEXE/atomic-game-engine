#pragma once

// Pairs of entities that either entity finds.
//
// For the pairs nothing looks at until one of the two is disturbed: the wall a
// crate sleeps against has to lead to the crate, whichever of them was touched.
// A pair holds a slot for as long as it is here, and its owner keeps what it
// knows about the pair in an array beside, at that slot.
//
// Adding and erasing are constant, and walking an entity's pairs costs the pairs
// it has. The order of a walk is not one to act on: sort what it finds.
//
// @tier L8 · shared

#include <engine/core/IdMap.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace engine::physics {

	class PairLinks {
	  public:
		// @return The pair's slot, one that was erased before any new one.
		uint32_t Add(ecs::Entity a, ecs::Entity b) {
			uint32_t slot = static_cast<uint32_t>(Rows.size());
			if (Vacant.empty()) {
				Rows.emplace_back();
			} else {
				slot = Vacant.back();
				Vacant.pop_back();
			}
			Row &row = Rows[slot];
			row.Side[0] = a;
			row.Side[1] = b;
			for (uint32_t side = 0; side < 2; side++) {
				const uint32_t link = slot * 2 + side, head = Heads.Find(row.Side[side].Id);
				row.Before[side] = NONE;
				row.After[side] = head;
				if (head != NONE) Rows[head / 2].Before[head % 2] = link;
				Heads.Set(row.Side[side].Id, link);
			}
			return slot;
		}

		void Erase(uint32_t slot) {
			Row &row = Rows[slot];
			for (uint32_t side = 0; side < 2; side++) {
				const uint32_t before = row.Before[side], after = row.After[side];
				if (after != NONE) Rows[after / 2].Before[after % 2] = before;
				if (before != NONE)
					Rows[before / 2].After[before % 2] = after;
				else if (after != NONE)
					Heads.Set(row.Side[side].Id, after);
				else
					Heads.Erase(row.Side[side].Id);
				row.Side[side] = ecs::NULL_ENTITY;
			}
			Vacant.push_back(slot);
		}

		// Calls `visit` with the slot of every pair the entity is in, the last one
		// added first. It may not add or erase.
		template <class Visit> void Each(ecs::Entity entity, Visit &&visit) const {
			for (uint32_t link = Heads.Find(entity.Id); link != NONE; link = Rows[link / 2].After[link % 2])
				visit(link / 2);
		}

		bool Holds(ecs::Entity entity) const {
			return Heads.Contains(entity.Id);
		}

		// A slot's two entities, null for a vacant one.
		//@{
		ecs::Entity A(uint32_t slot) const {
			return Rows[slot].Side[0];
		}
		ecs::Entity B(uint32_t slot) const {
			return Rows[slot].Side[1];
		}
		//@}

		// Slots given out so far, vacant ones among them.
		size_t Slots() const {
			return Rows.size();
		}
		size_t Size() const {
			return Rows.size() - Vacant.size();
		}

		void Clear() {
			Rows.clear();
			Vacant.clear();
			Heads.Clear();
		}

		size_t RetainedBytes() const {
			return Rows.capacity() * sizeof(Row) + Vacant.capacity() * sizeof(uint32_t) +
				   Heads.RetainedBytes();
		}
		size_t LiveBytes() const {
			return Size() * sizeof(Row) + Heads.Size() * (sizeof(uint64_t) + sizeof(uint32_t));
		}

	  private:
		static constexpr uint32_t NONE = core::IdMap::NOTHING;

		// One pair, in the list of each of its sides. A link is a slot and which
		// side of it, so the two lists a pair is in never mix.
		struct Row {
			ecs::Entity Side[2];
			uint32_t Before[2];
			uint32_t After[2];
		};

		std::vector<Row> Rows;
		std::vector<uint32_t> Vacant;
		core::IdMap Heads;
	};
}
