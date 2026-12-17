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
			return Codes[particle];
		}

		// Notes that a pass moved a particle, which is past nothing until the
		// next `Around`.
		void Moved(uint32_t particle) {
			Codes[particle] = 0;
		}

	  private:
		std::vector<uint8_t> Codes;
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
