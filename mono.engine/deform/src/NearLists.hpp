#pragma once

// Which particles, links and faces of a system lie near each collider, so a
// contact pass over a heap of small parts on a sheet looks at the few each
// part can touch instead of all of them for every part.
//
//     lists.Reset(system, colliders.size());         // as a step begins
//     lists.Follow(positions, previous);             // as a pass begins
//     const Near &near = lists.Of(c, ...);           // for each collider
//     for (const uint32_t f : near.Faces) ...
//
// A list is made with room for its particles and its collider to move, and
// made again once either has moved further, so what it leaves out is always
// too far to touch. Lists are in index order: a pass over one acts on what a
// pass over everything would, in the same order.
//
// @tier L9 · shared

#include "ParticleGeometry.hpp"

#include <engine/core/types/Vector3.hpp>

#include <cstdint>
#include <span>
#include <vector>

namespace engine::deform::detail {

	struct Near {
		// Every particle that could touch the collider, or be an end or corner
		// of a link or face that could.
		std::vector<uint32_t> Particles;
		std::vector<uint32_t> Links;
		std::vector<uint32_t> Faces;
	};

	class NearLists {
	  public:
		// Forgets every list and reads the system's links and faces afresh.
		void Reset(const ParticleSystem &system, size_t colliders);

		// Notes where particles are and where they began the substep: every
		// list holds for both.
		void Follow(std::span<const Vector3> positions, std::span<const Vector3> previous);

		// Notes that a pass moved particle `i` to `at`.
		void Moved(uint32_t i, const Vector3 &at) {
			const Vector3 d = at - Snapshot[i];
			Stale = Stale || !(d.MagnitudeSquared() <= Give * Give);
		}

		// Where a collider is and where it began the substep.
		struct Place {
			const FrameMath &End;
			const Vector3 &Shove;
			const FrameMath &Start;
			const Vector3 &StartShove;
		};

		// What lies near `collider`, the `c`th, as it stands at `place`, when
		// nothing further than `grow` from its surface can be touched.
		// `pushed` holds a number per particle, above 0 for those to keep in
		// the list however far they have gone; empty for none. The result
		// holds until something moves; ask again after each move, and `Builds`
		// tells whether the answer is a new list.
		const Near &
		Of(size_t c, const Collider &collider, const Place &place, float grow, std::span<const float> pushed);

		// How many lists have been made.
		uint64_t Builds = 0;

	  private:
		struct Entry {
			Near Lists;
			Vector3 Centre;
			// How far the collider may move and turn (as a chord of the unit
			// circle) from where the list was made, and the `grow` it allows.
			float Give = 0.0f;
			float Turn = 0.0f;
			float Grow = 0.0f;
			bool Made = false;
			bool All = false;
		};
		void Take();
		void Make(
			Entry &entry,
			const Collider &collider,
			const Place &place,
			float grow,
			std::span<const float> pushed
		);

		const ParticleSystem *System = nullptr;
		std::span<const Vector3> Positions;
		std::span<const Vector3> Previous;
		// Where particles were when lists were last started over, how far one
		// may move before they are again, and the longest link or face edge
		// then.
		std::vector<Vector3> Snapshot;
		float Give = 0.0f;
		float Longest = 0.0f;
		// Half the diagonal of the particles' box.
		float Extent = 0.0f;
		bool Stale = true;
		std::vector<Entry> Entries;
		// Every index, for a collider as large as the cloth.
		Near Everything;
		// Stretch links by their first end, faces by their first corner.
		std::vector<uint32_t> LinkStart, LinkItems, FaceStart, FaceItems;
		// The list each particle was last put in, as its number in `Builds`.
		std::vector<uint64_t> Listed;
	};
}
