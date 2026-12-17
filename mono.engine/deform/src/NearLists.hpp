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
// A list holds what is not all past one face of a box: the shape's own for one
// that is still or large (a floor, a table, a bar), or one it can turn in for a
// small one that moves.
//
// A list is made with room for its particles and its collider to move, and
// made again once either has moved further, so what it leaves out is always
// too far to touch. Lists are in index order: a pass over one acts on what a
// pass over everything would, in the same order.
//
// @tier L9 · shared

#include "ParticleGeometry.hpp"

#include <engine/core/types/Vector3.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::deform::detail {

	struct Near {
		// Every particle that could touch the collider, and every end and corner
		// of the links and faces listed.
		std::vector<uint32_t> Particles;
		std::vector<uint32_t> Links;
		std::vector<uint32_t> Faces;
	};

	class NearLists {
	  public:
		// Forgets every list and reads the system's links and faces afresh.
		// Links and faces are listed only for a `surface` that meets shapes;
		// `searched` gives particles room for the VBD search, which looks twice
		// a particle's path ahead.
		void Reset(const ParticleSystem &system, size_t colliders, bool surface, bool searched);

		// Notes where particles are and where they began the substep: every
		// list holds for both.
		void Follow(std::span<const Vector3> positions, std::span<const Vector3> previous);

		// Notes that a pass moved particle `i` to `at`.
		void Moved(uint32_t i, const Vector3 &at) {
			const Vector3 d = at - Snapshot[i];
			if (!(d.MagnitudeSquared() <= Give * Give) && !Loose[i]) Stale = true;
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
			// How it stood as the list was made, for a list by distance from the
			// shape itself: that holds only while it has not turned from there.
			glm::quat Facing{1.0f, 0.0f, 0.0f, 0.0f};
			bool Shaped = false;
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
		// The box a list is measured from: its centre in the world, its axes
		// there and its half size. An open one has no lower face.
		struct Frame {
			Vector3 Centre;
			Vector3 Axes[3] = {Vector3(1, 0, 0), Vector3(0, 1, 0), Vector3(0, 0, 1)};
			Vector3 Half;
			bool Open = false;
		};
		// Which faces of the box, moved out by `clear`, each particle is past, a
		// bit each. None for a loose or a NaN one.
		void Codes(const Frame &frame, float clear, std::vector<uint8_t> &codes) const;
		// Whether every particle but the loose ones is past one such face.
		bool Apart(const Frame &frame, float clear) const;
		void Gather(
			Near &lists,
			const Frame &frame,
			float particles,
			float links,
			float faces,
			std::span<const float> pushed
		);

		const ParticleSystem *System = nullptr;
		std::span<const Vector3> Positions;
		std::span<const Vector3> Previous;
		// Where particles were when lists were last started over, how far one
		// may move before they are again, and the longest link then.
		std::vector<Vector3> Snapshot;
		float Give = 0.0f;
		float Longest = 0.0f;
		// Particles that outran the rest: in every list, wherever they go.
		std::vector<uint8_t> Loose;
		bool AnyLoose = false;
		// How far each coordinate may go from the snapshot.
		std::vector<float> Room;
		std::vector<float> Came, Sorted;
		// The middle of the other particles' box and half its size.
		Vector3 Middle, Half;
		bool Stale = true;
		std::vector<Entry> Entries;
		// Every index, for a collider that moves too fast to make lists for.
		Near Everything;
		// Whole Stretch links as their index and ends, faces as theirs and
		// their corners.
		bool Surface = true, Searched = true;
		std::vector<std::array<uint32_t, 3>> Pairs;
		std::vector<std::array<uint32_t, 4>> Corners;
		std::vector<uint8_t> ParticleCodes, LinkCodes;
	};
}
