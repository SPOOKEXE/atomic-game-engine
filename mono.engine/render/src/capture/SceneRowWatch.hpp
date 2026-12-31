#pragma once

// Which rows of a view's draw list changed since the frame before.
//
// The producers of a draw list say only that something in it moved, and with a character
// on screen something always did. This keeps the rows of the last frame and compares, so
// the packing behind it follows the few rows that changed instead of asking after all of
// them again. Comparing reads each row once, which is less than packing it does.
//
// It gives two answers. The packing goes by places in the list, so for it a list of another
// length is a new one, unless somebody says what was written. Who asks what a picture shows
// does not care for places: for them the rows are matched by what they draw, and a part that
// came or went is one row and not all.
//
// **It gives up rather than cost more than it saves.** A list too long to keep, or one
// whose rows mostly changed, is answered with `Changes::Known` false, and after such a
// frame it rests for a while without reading or keeping anything.

#include <engine/render/presentation/WrittenRows.hpp>
#include <engine/scene/DrawInstance.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace engine::render {

	class SceneRowWatch {
	  public:
		// The longest list whose rows are kept. Of a longer one only a promise is believed.
		static constexpr size_t MAXIMUM_ROWS = 65'536;
		// A list with more than one changed row in this many is followed by a rest.
		static constexpr size_t BUSY_SHARE = 4;
		static constexpr uint32_t REST_FRAMES = 16;
		// How many lists the order stands for after a shader's values changed.
		static constexpr uint8_t ORDER_FRAMES = 64;

		struct Changes {
			// Whether the last list was compared, or was promised to be this one. When not, every
			// row may be another.
			bool Known = false;
			// How many rows the last list had, if that is known. All behind them are changed, and
			// those behind the end of this list are gone.
			size_t Had = 0;
			// Whether the changed rows differ in nothing but where they are and how big, so
			// that each still draws with the same things as before.
			bool PlacedOnly = true;
			// Whether the changed rows may stay in the order they were drawn in. The values an
			// authored shader reads may be others too then, which only decide what is drawn
			// together. False once in a while after such values, so that rows which came to
			// look alike are drawn together again.
			bool OrderStands = true;
			// Whether that is so only because such values have changed for long enough.
			bool OrderOld = false;
			// Whether it was promised that the rows are those of the last list, each perhaps
			// somewhere else. It may be so without `Known`, and says nothing of who moved.
			bool OnlyMoved = false;
			// The changed rows, ascending.
			std::span<const uint32_t> Rows;
			// Whether `Came` and `Gone` hold all that differs, wherever it stands in the list.
			// Only when that was asked for or nothing differs. It may be so without `Known`.
			bool Told = false;
			// The rows that are new, or others than they were, ascending.
			std::span<const uint32_t> Came;
			// What those were, and the rows that are no longer there, in no order.
			std::span<const scene::DrawInstance> Gone;
			// One more with every list. Who knows of the last one knows of all changes.
			uint64_t Sequence = 0;
		};

		// Compares a list with the last one given, and keeps it for the next.
		//
		// @param rows     The list.
		// @param revision A number that promises the same rows while it and the span stay
		//                 the same, or zero for no promise. See `View::InstanceRevision`.
		// @param tell     Whether to say what came and what is gone.
		// @param written  The rows written since an earlier revision, or null. When the last
		//                 list had that one, only these are compared, and the list may have
		//                 another length.
		// @return What changed. The spans are good until the next call.
		const Changes &Observe(
			std::span<const scene::DrawInstance> rows,
			uint64_t revision,
			bool tell = false,
			const WrittenRows *written = nullptr
		);

		// Forgets the last list, so that the next one counts as new.
		void Forget();

	  private:
		// One job's share of the comparison.
		struct Range {
			std::vector<uint32_t> Changed;
			std::vector<scene::DrawInstance> Before;
			bool PlacedOnly = true;
			bool OrderStands = true;
			// Whether another thing stands in the place of one.
			bool Swapped = false;
		};

		// Compares one row with the kept one, and notes what is another about it.
		void CompareRow(const scene::DrawInstance &now, size_t index, bool tell, Range &range);
		// Whether `Last` is `rows` but for the changed ones. For checks of who writes rows.
		bool OnlyThese(std::span<const scene::DrawInstance> rows) const;
		// Matches `rows` with `Last` by what they draw, and lists what came and what is gone.
		// Returns false when that is too much to be worth it.
		bool Match(std::span<const scene::DrawInstance> rows);
		// Gives a new row the place in `Last` of the same thing, for those in both lists.
		bool Pair(std::span<const scene::DrawInstance> rows);
		// Keeps the changed rows for the next list, and first says what they were if `tell`.
		void TakeUp(std::span<const scene::DrawInstance> rows, bool tell, bool swapped);
		// Says what came and what is gone where some rows stand in the places of others. One that
		// only stands elsewhere did neither.
		void TellFew(std::span<const scene::DrawInstance> rows);
		// Counts the lists since a shader's values changed, and says when they are enough.
		bool OrderIsOld(bool valued);
		// Whether so many changes are followed by a rest.
		static bool Busy(size_t changed, size_t rows);

		std::vector<scene::DrawInstance> Last;
		std::vector<Range> Ranges;
		std::vector<uint32_t> ChangedRows;
		// The rows of a `WrittenRows`, ascending.
		std::vector<uint32_t> Listed;
		std::vector<uint32_t> RowsCame;
		std::vector<scene::DrawInstance> RowsGone;
		// The entries of `RowsGone` by the thing they show, and those that only stand elsewhere.
		std::vector<std::pair<uint64_t, uint32_t>> BySource;
		std::vector<uint32_t> Stayed;
		// For each new row its place in `Last`, or `NOWHERE`.
		std::vector<uint32_t> Pairs;
		Changes Result;
		// The list a promise was given for.
		const scene::DrawInstance *PromisedRows = nullptr;
		size_t PromisedCount = 0;
		uint64_t PromisedRevision = 0;
		uint64_t Sequence = 0;
		uint32_t Resting = 0;
		// Lists since values changed that the order does not know of, zero for none.
		uint8_t OrderAge = 0;
		// Whether `Last` is the list of the call before.
		bool Ready = false;
	};
}
