#pragma once

// Facts of the rows of a draw list, kept from one frame to the next, and the orderings of
// `DrawInstance.hpp` that ask them in place of the rows.
//
// @tier shared

#include <engine/core/types/Vector3.hpp>
#include <engine/scene/DrawInstance.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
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
		};

		// Reads the rows, unless that was done under the same promise.
		//
		// @param rows    The draw list.
		// @param promise A number that promises the same rows while it and the span stay the
		//                same, or zero for none.
		// @return These facts from the second time a promise is given on, and null before
		//         that: a list that is another in every frame is not worth reading.
		// @threadsafe No.
		const RowFacts *Read(std::span<const DrawInstance> rows, uint64_t promise);

		// How many rows it knows.
		size_t Count() const {
			return Facts.size();
		}
		bool Has(uint32_t row, Fact fact) const {
			return row < Facts.size() && (Facts[row] & fact) != 0;
		}
		// Whether any row has a fact, so that a pass over all of them can be left out.
		bool Any(Fact fact) const {
			return (AnyFact & fact) != 0;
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
		// Rows of one look, as `GroupByLook` means it, have one number under `Looks`.
		uint32_t LookOf(uint32_t row) const {
			return RowLooks[row];
		}
		uint32_t Looks() const {
			return LookCount;
		}

	  private:
		const DrawInstance *Of = nullptr;
		size_t Rows = 0;
		uint64_t Promise = 0;
		bool Ready = false;
		uint8_t AnyFact = 0;
		std::vector<uint8_t> Facts;
		std::vector<core::Vector3> Places;
		std::vector<uint32_t> RowLooks;
		std::vector<uint64_t> Hashes;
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
