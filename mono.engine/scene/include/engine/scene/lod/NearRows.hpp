#pragma once

// The rows of a draw list that are not past their hide distance, kept from one frame to
// the next.
//
// `HideByDistance` makes that list for one eye. Made anew in every frame it is a copy of
// all rows, and nobody after it can know that they are the rows of the frame before. While
// an eye moves few rows cross their distance, so here the distances alone are asked again. A
// row that goes gives its place to the last one, and one that comes stands behind all others.
//
// @tier shared

#include <engine/core/types/Vector3.hpp>
#include <engine/scene/DrawInstance.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::scene {

	// The rows that one eye is near enough to see. One for each eye, kept between frames.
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
		// @param written The rows that may be others since then, in any order. New ones are
		//                behind all others, and those that are gone were the last.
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

		// The rows that are left, until the next `Read`.
		std::span<const DrawInstance> Rows() const {
			return Kept;
		}
		// The promise `Rows` had before `Written` of them were written, zero when the last
		// `Read` made the list anew.
		uint64_t From() const {
			return Before;
		}
		// Some may be behind the last one of `Rows` by now.
		std::span<const uint32_t> Written() const {
			return Renewed;
		}
		// Whether a place of `Rows` may have another row than it had with `From`, and how many
		// rows there were then.
		bool Replaced() const {
			return Crossed;
		}
		size_t Had() const {
			return Held;
		}

		// Finds where marked rows stand in `Rows`, leaving out those that are hidden.
		//
		// @param marked   Ascending indices into the rows last read.
		// @param retained Cleared, then filled with indices into `Rows`, ascending.
		void Carry(std::span<const uint32_t> marked, std::vector<uint32_t> &retained) const;

		// Gives the memory back, for a view whose rows have no distance any more.
		void Clear();

	  private:
		// A row that has a hide distance.
		struct Hider {
			core::Vector3 Place;
			float Distance = 0.0f;
			uint32_t Row = 0;
		};
		static constexpr uint32_t NOWHERE = 0xFFFFFFFFu;

		// Takes up the written rows and the eye.
		void Follow(
			std::span<const DrawInstance> rows,
			const core::Vector3 &eye,
			float scale,
			std::span<const uint32_t> written
		);
		uint64_t PromiseOf(uint64_t promise) const;
		void TakeOut(uint32_t row);
		void Append(const DrawInstance &instance, uint32_t row);

		std::vector<DrawInstance> Kept;
		// Which row each of `Kept` is, and where in it each row is, or `NOWHERE`.
		std::vector<uint32_t> KeptRows;
		std::vector<uint32_t> Places;
		// Ascending by row.
		std::vector<Hider> Hiders;
		std::vector<uint32_t> Renewed;
		size_t Held = 0;
		bool Crossed = false;
		uint64_t Promise = 0;
		uint64_t Before = 0;
		// Which choice of rows this is.
		uint64_t Choice = 0;
	};
}
