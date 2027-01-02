#pragma once

// One fact about the thing in each slot of a view.
//
// The slots of a view are those of the scene and behind them those of the camera, which name
// things of the scene again in the order they are drawn. A fact is kept once, for the scene
// slot, and a camera slot finds it there. A copy of thirty of these for everything in sight
// cost a third of the processor time of a frame while the camera flew.

#include <cstddef>
#include <cstdint>
#include <vector>

namespace engine::render {
	template <typename Value> class SlotTable {
	  public:
		// @param cameraSlots The scene slot that each camera slot came from. Has to outlive this.
		explicit SlotTable(const std::vector<uint32_t> &cameraSlots) : Camera(cameraSlots) {}
		SlotTable(const SlotTable &) = delete;
		SlotTable &operator=(const SlotTable &) = delete;

		// Of any slot. A write to a camera slot is one to the scene slot it came from.
		Value &operator[](size_t slot) {
			return Rows[RowOf(slot)];
		}
		const Value &operator[](size_t slot) const {
			return Rows[RowOf(slot)];
		}
		// How many slots there are, the camera's too.
		size_t size() const {
			return Rows.size() + Camera.size();
		}
		// What is kept, one for each scene slot.
		std::vector<Value> &Kept() {
			return Rows;
		}

	  private:
		size_t RowOf(size_t slot) const {
			const size_t scene = Rows.size();
			return slot < scene ? slot : Camera[slot - scene];
		}

		std::vector<Value> Rows;
		const std::vector<uint32_t> &Camera;
	};
}
