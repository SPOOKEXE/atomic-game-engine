#pragma once

// Which rows of a view's draw list changed since the frame before.
//
// The producers of a draw list say only that something in it moved, and with a character
// on screen something always did. This keeps the rows of the last frame and compares, so
// the packing behind it follows the few rows that changed instead of asking after all of
// them again. Comparing reads each row once, which is less than packing it does.
//
// **It gives up rather than cost more than it saves.** A list too long to keep, or one
// whose rows mostly changed, is answered with `Changes::Known` false, and after such a
// frame it rests for a while without reading or keeping anything.

#include <engine/scene/DrawInstance.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::render {

	class SceneRowWatch {
	  public:
		// The longest list whose rows are kept. Of a longer one only a promise is believed.
		static constexpr size_t MAXIMUM_ROWS = 65'536;
		// A list with more than one changed row in this many is followed by a rest.
		static constexpr size_t BUSY_SHARE = 4;
		static constexpr uint32_t REST_FRAMES = 16;

		struct Changes {
			// Whether the last list had as many rows and was compared, or was promised to be
			// this one. When not, every row may be another.
			bool Known = false;
			// Whether the changed rows differ in nothing but where they are and how big, so
			// that each still draws with the same things as before.
			bool PlacedOnly = true;
			// The changed rows, ascending.
			std::span<const uint32_t> Rows;
			// What each of those was, if that was asked for.
			std::span<const scene::DrawInstance> Before;
			// One more with every list. Who knows of the last one knows of all changes.
			uint64_t Sequence = 0;
		};

		// Compares a list with the last one given, and keeps it for the next.
		//
		// @param rows     The list.
		// @param revision A number that promises the same rows while it and the span stay
		//                 the same, or zero for no promise. See `View::InstanceRevision`.
		// @param before   Whether to tell what the changed rows were.
		// @return What changed. The spans are good until the next call.
		const Changes &
		Observe(std::span<const scene::DrawInstance> rows, uint64_t revision, bool before = false);

		// Forgets the last list, so that the next one counts as new.
		void Forget();

	  private:
		// One job's share of the comparison.
		struct Range {
			std::vector<uint32_t> Changed;
			std::vector<scene::DrawInstance> Before;
			bool PlacedOnly = true;
		};

		std::vector<scene::DrawInstance> Last;
		std::vector<Range> Ranges;
		std::vector<uint32_t> ChangedRows;
		std::vector<scene::DrawInstance> RowsBefore;
		Changes Result;
		// The list a promise was given for.
		const scene::DrawInstance *PromisedRows = nullptr;
		size_t PromisedCount = 0;
		uint64_t PromisedRevision = 0;
		uint64_t Sequence = 0;
		uint32_t Resting = 0;
		// Whether `Last` is the list of the call before.
		bool Ready = false;
	};
}
