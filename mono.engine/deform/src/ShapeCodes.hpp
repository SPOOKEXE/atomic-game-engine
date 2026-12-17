#pragma once

// Which faces of the box round a shape each listed particle is past, four
// particles at a time, so a contact pass passes over every particle, link and
// face that lies wholly past one of them and looks closer at the few left.
//
//     codes.Around(collider, place, list, positions, previous, half, skin, Past::Now);
//     if ((codes[a] & codes[b]) != 0) ...        // the link is clear
//     if (!codes.Hold(end, shove)) ...           // the shape has been pushed
//
// @tier L9 · shared

#include "ParticleGeometry.hpp"

#include <engine/core/math/Four.hpp>
#include <engine/core/types/Vector3.hpp>

#include <cstdint>
#include <span>
#include <vector>

namespace engine::deform::detail {

	// Where a shape stands and where it began the substep: its frame each time
	// and how far contacts have pushed it.
	struct ShapePlace {
		const FrameMath &End;
		const Vector3 &Shove;
		const FrameMath &Start;
		const Vector3 &StartShove;
	};

	// The box round a shape in its own frame, half its size. A plane's is all
	// that lies under it, so it has no lower face.
	Vector3 HalfBox(const Collider &collider);

	class ShapeCodes {
	  public:
		// What counts as past a face: where a particle is now, where it is now
		// and began the substep both, or where it is now by more than the
		// furthest of the list has gone, as a face may be (`FaceCrossing`). One
		// flung far beyond the others is then past nothing.
		enum class Past : uint8_t { Now, Throughout, Crossing };

		// Reads each listed particle against the box of half size `half` and
		// `skin` more round `collider`. A pushable one has some room to move.
		void Around(
			const Collider &collider,
			const ShapePlace &place,
			std::span<const uint32_t> list,
			std::span<const Vector3> positions,
			std::span<const Vector3> previous,
			const Vector3 &half,
			float skin,
			Past past
		);

		// Whether the shape is still where the codes hold.
		bool Hold(const FrameMath &end, const Vector3 &shove) const;

		// A bit for each such face. None for a NaN place, which is past nothing.
		uint8_t operator[](uint32_t particle) const {
			return Codes[particle] & PAST;
		}

		// Whether a face may have crossed one of the points of the shape's
		// `grid`, read for `Past::Crossing`: the corners, edge and face middles
		// and centre of a box of that half size (a fourth lane of 0). Most
		// faces over a large box lie between its points.
		bool NearGrid(uint32_t i, uint32_t j, uint32_t k, core::Four grid) const {
			using core::Four;
			if ((Codes[i] & Codes[j] & Codes[k] & PLACED) == 0) return true;
			const Four a = Four::Load(&At[i * 4u]), b = Four::Load(&At[j * 4u]), c = Four::Load(&At[k * 4u]);
			const Four none = Four::Of(0.0f), grown = Four::Of(Grown), back = none - grid;
			const Four low = Four::Min(Four::Min(a, b), c) - grown,
					   high = Four::Max(Four::Max(a, b), c) + grown;
			const uint32_t hit = (Four::MaskUpTo(low, grid) & Four::MaskUpTo(grid, high)) |
								 (Four::MaskUpTo(low, none) & Four::MaskUpTo(none, high)) |
								 (Four::MaskUpTo(low, back) & Four::MaskUpTo(back, high));
			return hit == 15u;
		}

		// Notes that a pass moved a particle, which is past nothing until the
		// next `Around`.
		void Moved(uint32_t particle) {
			Codes[particle] = 0;
		}

	  private:
		// The bits for the faces, and one for a particle whose place in `At`
		// and the list's growth both hold.
		static constexpr uint8_t PAST = 63, PLACED = 64;

		std::vector<uint8_t> Codes;
		// Each particle in the shape's frame, four floats each, and how far
		// round a face the shape may be met, both for `Past::Crossing`.
		std::vector<float> At;
		float Grown = 0.0f;
		// Places now and then, by place in the list, padded to fours.
		std::vector<float> X, Y, Z, OldX, OldY, OldZ;
		// How far each went between the two.
		std::vector<float> Gone;
		// Where the shape was, how far it may go, and the furthest coordinate
		// any particle has in its frame.
		Vector3 Centre;
		glm::quat Turn{1.0f, 0.0f, 0.0f, 0.0f};
		float Room = 0.0f;
		float Largest = 0.0f;
	};
}
