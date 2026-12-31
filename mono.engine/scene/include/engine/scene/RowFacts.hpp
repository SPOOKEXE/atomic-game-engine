#pragma once

// Facts of the rows of a draw list, kept from one frame to the next, and the orderings of
// `DrawInstance.hpp` that ask them in place of the rows.
//
// @tier shared

#include <engine/core/types/Vector3.hpp>
#include <engine/scene/DrawInstance.hpp>

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

namespace engine::scene {

	// What the passes of a view ask of each row of a draw list, side by side.
	//
	// A row is some hundreds of bytes, and a view of a hundred thousand of them is asked for
	// one field here and one there by pass after pass. Most lists are the same from frame to
	// frame, so the answers are kept.
	//
	// @since v0.28
	class RowFacts {
	  public:
		enum Fact : uint8_t {
			// `IsTransparent`.
			TRANSPARENT = 1,
			// It shows a surface.
			SURFACE = 2,
			// `MayEndInImpostor`.
			IMPOSTOR = 4,
			// It has bones.
			SKINNED = 8,
			// It casts a shadow.
			CASTS = 16,
		};

		// Reads the rows, unless that was done under the same promise, and only the written
		// ones where the caller can say which those are.
		//
		// @param rows    The draw list.
		// @param promise A number that promises the same rows while it and the span stay the
		//                same, or zero for none.
		// @param from    The promise these rows had before `written` of them were written, or
		//                zero when nobody knows. It names the rows wherever they lay then, so
		//                no two lists may share it.
		// @param written The rows that may be others since then, in any order. New ones are
		//                behind all others, and those that are gone were the last.
		// @param moved   Whether any other row may stand somewhere else, and is the same in
		//                all else.
		// @return These facts from the second time a promise is given on, or from the first
		//         that goes on from the last one, and null before that: a list that is another
		//         in every frame is not worth reading.
		// @threadsafe No.
		const RowFacts *Read(
			std::span<const DrawInstance> rows,
			uint64_t promise,
			uint64_t from = 0,
			std::span<const uint32_t> written = {},
			bool moved = false
		);

		// How many rows it knows.
		size_t Count() const {
			return Facts.size();
		}
		bool Has(uint32_t row, Fact fact) const {
			return row < Facts.size() && (Facts[row] & fact) != 0;
		}
		// Whether any row has a fact, so that a pass over all of them can be left out.
		bool Any(Fact fact) const {
			return With[std::countr_zero(uint8_t(fact))] != 0;
		}
		// The facts and the looks of all rows, for a walk that asks for thousands of them.
		std::span<const uint8_t> AllFacts() const {
			return Facts;
		}
		std::span<const uint32_t> AllLooks() const {
			return RowLooks;
		}
		// Where the row is.
		const core::Vector3 &PlaceOf(uint32_t row) const {
			return Places[row];
		}
		// Rows of one look, as `GroupByLook` means it, have one number under `Looks`. A number
		// may be left without a row.
		uint32_t LookOf(uint32_t row) const {
			return RowLooks[row];
		}
		// `LookBesideValues` of the row.
		uint64_t LookBesideValuesOf(uint32_t row) const {
			return Stems[row];
		}
		uint32_t Looks() const {
			return LookCount;
		}

	  private:
		// What the row at one place is now, but for the number of its look.
		void Take(size_t at, const DrawInstance &row);
		void Tally(uint8_t facts, size_t by);

		const DrawInstance *Of = nullptr;
		size_t Rows = 0;
		uint64_t Promise = 0;
		bool Ready = false;
		// How many rows have each fact.
		std::array<size_t, 5> With{};
		std::vector<uint8_t> Facts;
		std::vector<core::Vector3> Places;
		std::vector<uint32_t> RowLooks;
		std::vector<uint64_t> Hashes;
		std::vector<uint64_t> Stems;
		// The number of each look that was met since all rows were read.
		std::unordered_map<uint64_t, uint32_t> Numbers;
		uint32_t LookCount = 0;
	};

	// The functions of the same names in `DrawInstance.hpp`, which give the same answers. With
	// no facts, or with those of a list of another length, they ask the rows themselves.
	//@{
	size_t OrderSubset(
		std::span<const DrawInstance> instances,
		std::span<const uint32_t> from,
		const core::Vector3 &eye,
		std::vector<uint32_t> &order,
		const RowFacts *facts
	);
	size_t OrderAlong(
		std::span<const DrawInstance> instances,
		std::span<const uint32_t> from,
		const core::Vector3 &along,
		std::vector<uint32_t> &order,
		const RowFacts *facts
	);
	size_t PartitionCasters(
		std::span<const DrawInstance> instances, std::span<uint32_t> order, const RowFacts *facts
	);
	size_t PartitionSurfaces(
		std::span<const DrawInstance> instances, std::span<uint32_t> order, const RowFacts *facts
	);
	bool GroupByLook(
		std::span<const DrawInstance> instances,
		std::span<uint32_t> order,
		LookGrouping &storage,
		const RowFacts *facts
	);
	//@}
}
