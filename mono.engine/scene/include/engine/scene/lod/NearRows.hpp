#pragma once

// The rows of a draw list that are not past their hide distance, kept from one frame to
// the next.
//
// `HideByDistance` makes that list for one eye. Made anew in every frame it is a copy of
// all rows, and nobody after it can know that they are the rows of the frame before. While
// an eye moves few rows cross their distance, so here the distances alone are asked again.
//
// @tier shared

#include <engine/core/types/Vector3.hpp>
#include <engine/scene/DrawInstance.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::scene {

	class NearRows {
	  public:
		// Has the list follow the rows and the eye.
		//
		// @param rows    The view's rows.
		// @param promise A number that promises the same rows, wherever they lie, or zero.
		// @param eye     The view's culling eye.
		// @param scale   The eye's `Viewer::DistanceScale`.
		// @param from    The promise the rows had before `written` of them were written, or
		//                zero when nobody knows.
		// @param written The rows that may be others since then, in any order.
		// @return The promise of `Rows`, zero when `promise` is.
		// @threadsafe No.
		uint64_t Read(
			std::span<const DrawInstance> rows,
			uint64_t promise,
			const core::Vector3 &eye,
			float scale = 1.0f,
			uint64_t from = 0,
			std::span<const uint32_t> written = {}
		);

		// The rows that are left, in their order, until the next `Read`.
		std::span<const DrawInstance> Rows() const {
			return Kept;
		}
		// The promise `Rows` had before `Written` of them were written, zero when the last
		// `Read` made the list anew.
		uint64_t From() const {
			return Before;
		}
		std::span<const uint32_t> Written() const {
			return Renewed;
		}

		// Finds where marked rows stand in `Rows`, leaving out those that are hidden.
		//
		// @param marked   Ascending indices into the rows last read.
		// @param retained Cleared, then filled with indices into `Rows`.
		void Carry(std::span<const uint32_t> marked, std::vector<uint32_t> &retained) const;

		// Gives the memory back, for a view whose rows have no distance any more.
		void Clear();

	  private:
		// A row that has a hide distance.
		struct Hider {
			core::Vector3 Place;
			float Distance = 0.0f;
			uint32_t Row = 0;
			bool Hidden = false;
		};

		// Takes up the written rows and the eye where no row comes or goes over it.
		bool Follow(
			std::span<const DrawInstance> rows,
			const core::Vector3 &eye,
			float scale,
			std::span<const uint32_t> written
		);
		uint64_t PromiseOf(uint64_t promise) const;

		std::vector<DrawInstance> Kept;
		// Both ascending by row.
		std::vector<Hider> Hiders;
		std::vector<uint32_t> Gone;
		std::vector<uint32_t> Renewed;
		size_t Count = 0;
		uint64_t Promise = 0;
		uint64_t Before = 0;
		// Which choice of rows this is.
		uint64_t Choice = 0;
	};
}
