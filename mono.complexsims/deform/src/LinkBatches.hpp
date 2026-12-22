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

	// Copies `positions` in, with one more place a share for the empty lanes.
	void ToPlaces(std::span<const Vector3> positions, std::vector<Place4> &places, uint32_t shares = 1);
	void FromPlaces(const std::vector<Place4> &places, std::span<Vector3> positions);

	class LinkBatches {
	  public:
		// Notes the links as they are now: the order is worked out again when
		// they are not as they were. `stretchOnly` leaves every kind but
		// Stretch out.
		void Follow(std::span<const Link> links, bool stretchOnly);

		// Whether the links are in order for these weights already.
		bool Current(std::span<const float> weights) const;
		// Orders the links for these weights, and says whether it paid. With
		// `shareOf`, each particle's share of the system, the links of each of
		// `shares` are batched apart: shares no link joins may then be passed
		// over at the same time.
		bool
		Ready(std::span<const float> weights, std::span<const uint32_t> shareOf = {}, uint32_t shares = 1);
		// Has the next `Ready` order them again.
		void Forget() {
			Ordered = false;
		}

		// Zeroes every multiplier and reads the compliances for a substep of
		// `h2` seconds squared.
		void Begin(float h2);
		// One pass over links that hold their rest length with a compliance, of
		// every share or of one.
		void Pull(std::vector<Place4> &places) {
			Pull(places, Batches);
		}
		void Pull(std::vector<Place4> &places, uint32_t share) {
			Pull(places, Of(share));
		}
		// One pass over links that only pull, past their rest, with none.
		void Tether(std::vector<Place4> &places) {
			Tether(places, Batches);
		}
		void Tether(std::vector<Place4> &places, uint32_t share) {
			Tether(places, Of(share));
		}

		// Zeroes every pull, for passes that hold links within `1 + limit` of
		// their rest.
		void BeginLimit(float limit);
		// One pass, each change over-relaxed by `relax`; returns whether every
		// change was within `tolerance` of the longest the link may be.
		bool Limit(std::vector<Place4> &places, float relax, float tolerance);

	  private:
		// Four links, by the particles they join. An empty lane joins its
		// share's place past the last particle to itself.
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
		void Order(std::span<const float> weights, std::span<const uint32_t> shareOf, uint32_t shares);
		static void Pull(std::vector<Place4> &places, std::span<Batch> batches);
		static void Tether(std::vector<Place4> &places, std::span<Batch> batches);
		std::span<Batch> Of(uint32_t share) {
			return std::span(Batches).subspan(ShareStart[share], ShareStart[share + 1] - ShareStart[share]);
		}

		std::vector<Link> Links;
		std::vector<float> Weights;
		bool StretchOnly = false;
		bool Ordered = false;
		bool Pays = false;
		float H2 = 0.0f;
		// Share by share, from `ShareStart[share]`.
		std::vector<Batch> Batches;
		std::vector<uint32_t> ShareStart;
	};

	// An order for links built from a mesh. Built by corner, nearly every link
	// shares a particle with the one before it, so a pass over them waits on
	// each in turn and fills a batch with fewer than three. Here each link goes
	// in the first colour that no earlier link sharing one of its particles
	// holds, colours one after another and each in the given order, so the
	// links of a colour go four at a time. Returns, for each place in the new
	// order, the link that goes there.
	std::vector<uint32_t> ColourOrder(std::span<const Link> links, size_t particles);

	// A particle system's links, tethers and limited links in batches, and
	// which of the first two this substep solves so.
	struct LinkOrder {
		// Readies links and tethers for a substep with these weights, in shares
		// that no link or tether joins and that are each worth a worker's while.
		void Ready(const ParticleSystem &system, std::span<const float> weights);

		LinkBatches Links, Tethers, Limited;
		bool LinksReady = false, TethersReady = false;
		std::vector<Place4> Places;
		std::vector<uint32_t> ShareOf;
		uint32_t Shares = 1;
	};
}
