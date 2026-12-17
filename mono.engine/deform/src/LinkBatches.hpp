#pragma once

// Links solved four at a time with the answer solving them one by one gives,
// to the bit.
//
// A link's result depends on the order only through the particles it shares
// with others, so links that share none may go together, and each link only has
// to come after the earlier ones it shares a particle with. A particle of no
// weight never moves, so sharing one orders nothing.
//
//     batches.Follow(links, stretchOnly);         // as a step begins
//     if (batches.Ready(weights)) { ... }         // as a substep begins
//
// Not ready means too few links could go together to be worth it (one rope, a
// star), and the caller solves them one by one.
//
// @tier L9 · shared

#include <engine/core/types/Vector3.hpp>
#include <engine/deform/ParticleSystem.hpp>

#include <cstdint>
#include <span>
#include <vector>

namespace engine::deform::detail {

	// A particle's place as four floats, so one store is what the next load
	// wants. The last is 0.
	struct alignas(16) Place4 {
		float V[4] = {};
	};

	// Copies `positions` in, with one more place for the empty lanes.
	void ToPlaces(std::span<const Vector3> positions, std::vector<Place4> &places);
	void FromPlaces(const std::vector<Place4> &places, std::span<Vector3> positions);

	class LinkBatches {
	  public:
		// Notes the links as they are now: the order is worked out again when
		// they are not as they were. `stretchOnly` leaves every kind but
		// Stretch out.
		void Follow(std::span<const Link> links, bool stretchOnly);

		// Orders the links for these weights, and says whether it paid.
		bool Ready(std::span<const float> weights);

		// Zeroes every multiplier and reads the compliances for a substep of
		// `h2` seconds squared.
		void Begin(float h2);
		// One pass over links that hold their rest length with a compliance.
		void Pull(std::vector<Place4> &places);
		// One pass over links that only pull, past their rest, with none.
		void Tether(std::vector<Place4> &places);

		// Zeroes every pull, for passes that hold links within `1 + limit` of
		// their rest.
		void BeginLimit(float limit);
		// One pass, each change over-relaxed by `relax`; returns whether every
		// change was within `tolerance` of the longest the link may be.
		bool Limit(std::vector<Place4> &places, float relax, float tolerance);

	  private:
		// Four links, by the particles they join. An empty lane joins the
		// place past the last particle to itself.
		struct alignas(16) Batch {
			uint32_t A[4], B[4];
			float WeightA[4], WeightB[4], Weight[4];
			float Rest[4], Compliance[4], Alpha[4];
			// The multiplier, or how far a limit has drawn the ends together.
			float Lambda[4];
			// All ones for a lane whose link only pulls, else 0.
			uint32_t Tether[4];
			bool AnyTether = false;
		};
		void Order(std::span<const float> weights);

		std::vector<Link> Links;
		std::vector<float> Weights;
		bool StretchOnly = false;
		bool Ordered = false;
		bool Pays = false;
		float H2 = 0.0f;
		std::vector<Batch> Batches;
	};

	// A particle system's links, tethers and limited links in batches, and
	// which of the first two this substep solves so.
	struct LinkOrder {
		LinkBatches Links, Tethers, Limited;
		bool LinksReady = false, TethersReady = false;
		std::vector<Place4> Places;
	};
}
