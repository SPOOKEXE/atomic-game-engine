// See `LinkBatches.hpp`.

#include "LinkBatches.hpp"

#include "Four.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <numeric>
#include <type_traits>

namespace engine::deform::detail {

	namespace {
		// Fewer links a batch than this are solved quicker one by one.
		constexpr float LEAST_FILL = 2.0f;
		// Links and tethers a share has at least: some 50 microseconds of passes
		// a substep of three iterations, which waking a worker must not outweigh.
		constexpr uint32_t LEAST_SHARE = 3000;

		// The links' offsets from A to B, one link a lane, and their places.
		struct Gather {
			Gather(const Place4 *places, const uint32_t *a, const uint32_t *b) {
				Four d[4];
				for (int k = 0; k < 4; ++k) {
					A[k] = Four::Load(places[a[k]].V);
					B[k] = Four::Load(places[b[k]].V);
					d[k] = B[k] - A[k];
				}
				Four::Transpose(d[0], d[1], d[2], d[3]);
				X = d[0], Y = d[1], Z = d[2];
			}

			Four Squared() const {
				return X * X + Y * Y + Z * Z;
			}

			// Moves each A by `scale` times its offset and weight and each B the
			// other way: toward each other where `scale` is positive.
			void
			Draw(Place4 *places, const uint32_t *a, const uint32_t *b, Four scale, Four wa, Four wb) const {
				const Four x = X * scale, y = Y * scale, z = Z * scale;
				Four toA[4] = {x * wa, y * wa, z * wa, Four::Of(0.0f)};
				Four toB[4] = {x * wb, y * wb, z * wb, Four::Of(0.0f)};
				Four::Transpose(toA[0], toA[1], toA[2], toA[3]);
				Four::Transpose(toB[0], toB[1], toB[2], toB[3]);
				for (int k = 0; k < 4; ++k) {
					(A[k] + toA[k]).Store(places[a[k]].V);
					(B[k] - toB[k]).Store(places[b[k]].V);
				}
			}

			Four A[4], B[4], X, Y, Z;
		};

		// As `std::max(low, v)` and `std::min(v, high)`.
		Four AtLeast(Four low, Four v) {
			return Four::WhereOver(v, low, v, low);
		}
		Four AtMost(Four v, Four high) {
			return Four::WhereOver(v, high, high, v);
		}
	}

	void ToPlaces(std::span<const Vector3> positions, std::vector<Place4> &places, uint32_t shares) {
		places.resize(positions.size() + shares);
		for (size_t i = 0; i < positions.size(); ++i)
			places[i] = {{positions[i].X, positions[i].Y, positions[i].Z, 0.0f}};
		std::fill(places.begin() + ptrdiff_t(positions.size()), places.end(), Place4());
	}

	void FromPlaces(const std::vector<Place4> &places, std::span<Vector3> positions) {
		for (size_t i = 0; i < positions.size(); ++i)
			positions[i] = Vector3(places[i].V[0], places[i].V[1], places[i].V[2]);
	}

	std::vector<uint32_t> ColourOrder(std::span<const Link> links, size_t particles) {
		// The colours each particle's links hold so far, a bit each. A link
		// that finds all 64 taken goes after every colour.
		constexpr uint32_t COLOURS = 64;
		std::vector<uint64_t> taken(particles, 0);
		std::vector<uint32_t> colour(links.size()), count(COLOURS + 1, 0);
		for (size_t l = 0; l < links.size(); ++l) {
			const Link &link = links[l];
			const bool inside = link.A < particles && link.B < particles;
			const uint64_t free = inside ? ~(taken[link.A] | taken[link.B]) : 0;
			colour[l] = free == 0 ? COLOURS : uint32_t(std::countr_zero(free));
			if (colour[l] < COLOURS) {
				taken[link.A] |= uint64_t(1) << colour[l];
				taken[link.B] |= uint64_t(1) << colour[l];
			}
			++count[colour[l]];
		}
		std::exclusive_scan(count.begin(), count.end(), count.begin(), 0u);
		std::vector<uint32_t> order(links.size());
		for (uint32_t l = 0; l < uint32_t(links.size()); ++l)
			order[count[colour[l]]++] = l;
		return order;
	}

	void LinkBatches::Follow(std::span<const Link> links, bool stretchOnly, std::span<const float> dampings) {
		static_assert(std::is_trivially_copyable_v<Link>);
		if (StretchOnly == stretchOnly && links.size() == Links.size() &&
			(links.empty() || std::memcmp(links.data(), Links.data(), links.size_bytes()) == 0) &&
			dampings.size() == Dampings.size() &&
			(dampings.empty() || std::memcmp(dampings.data(), Dampings.data(), dampings.size_bytes()) == 0))
			return;
		StretchOnly = stretchOnly;
		Links.assign(links.begin(), links.end());
		Dampings.assign(dampings.begin(), dampings.end());
		Ordered = false;
	}

	bool LinkBatches::Current(std::span<const float> weights) const {
		return Ordered && weights.size() == Weights.size() &&
			   (weights.empty() || std::memcmp(weights.data(), Weights.data(), weights.size_bytes()) == 0);
	}

	bool
	LinkBatches::Ready(std::span<const float> weights, std::span<const uint32_t> shareOf, uint32_t shares) {
		if (!Current(weights)) Order(weights, shareOf, shares);
		return Pays;
	}

	void LinkOrder::Ready(const ParticleSystem &system, std::span<const float> weights) {
		if (!Links.Current(weights) || !Tethers.Current(weights)) {
			Links.Forget();
			Tethers.Forget();
			const uint32_t n = uint32_t(weights.size());
			// Each particle's piece, by its lowest particle: what links and
			// tethers join. A held particle joins too, though it never moves,
			// as every pass writes it back where it was.
			std::vector<uint32_t> piece(n), count(n, 0);
			std::iota(piece.begin(), piece.end(), 0u);
			auto root = [&](uint32_t p) {
				while (piece[p] != p)
					p = piece[p] = piece[piece[p]];
				return p;
			};
			const std::span<const Link> all[2] = {system.Links, system.Tethers};
			auto join = [&](const Link &link) {
				const uint32_t a = root(link.A), b = root(link.B);
				piece[std::max(a, b)] = std::min(a, b);
			};
			for (const std::span<const Link> links : all)
				for (const Link &link : links)
					join(link);
			for (const std::span<const Link> links : all)
				for (const Link &link : links)
					++count[root(link.A)];
			// Pieces go in shares in the order of their lowest particles. What
			// is left over joins the last.
			std::vector<uint32_t> shareOfPiece(n, 0);
			uint32_t share = 0, held = 0, left = uint32_t(system.Links.size() + system.Tethers.size());
			for (uint32_t p = 0; p < n; ++p) {
				if (piece[p] != p) continue;
				if (held >= LEAST_SHARE && left >= LEAST_SHARE) ++share, held = 0;
				shareOfPiece[p] = share;
				held += count[p];
				left -= count[p];
			}
			Shares = share + 1;
			ShareOf.resize(n);
			for (uint32_t p = 0; p < n; ++p)
				ShareOf[p] = shareOfPiece[root(p)];
		}
		LinksReady = Links.Ready(weights, ShareOf, Shares);
		TethersReady = Tethers.Ready(weights, ShareOf, Shares);
		// A cap joins what its link joins, so the shares hold for it.
		CapsReady = !system.LinkCaps.empty() && Caps.Ready(weights, ShareOf, Shares);
	}

	void
	LinkBatches::Order(std::span<const float> weights, std::span<const uint32_t> shareOf, uint32_t shares) {
		const uint32_t n = uint32_t(weights.size());
		Weights.assign(weights.begin(), weights.end());
		Ordered = true;
		Batches.clear();
		Seconds.clear();
		Gammas.clear();
		H2 = 0.0f;

		// How many links must come before each, one after another.
		std::vector<uint32_t> depth(n, 0), level, order;
		std::vector<uint32_t> held, share;
		for (uint32_t l = 0; l < Links.size(); ++l) {
			const Link &link = Links[l];
			if (link.Torn || (StretchOnly && link.Kind != LinkKind::Stretch)) continue;
			const bool a = weights[link.A] != 0.0f, b = weights[link.B] != 0.0f;
			if (weights[link.A] + weights[link.B] == 0.0f) continue;
			const uint32_t at = std::max(a ? depth[link.A] : 0, b ? depth[link.B] : 0);
			if (a) depth[link.A] = at + 1;
			if (b) depth[link.B] = at + 1;
			held.push_back(l);
			share.push_back(shareOf.empty() ? 0 : shareOf[link.A]);
			level.push_back(at);
		}
		order.resize(held.size());
		std::iota(order.begin(), order.end(), 0u);
		std::stable_sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) {
			return std::pair(share[a], level[a]) < std::pair(share[b], level[b]);
		});

		// Each goes in the first batch with room after those it must follow.
		std::vector<uint32_t> after(n, 0), filled, next;
		auto open = [&](uint32_t batch) {
			uint32_t at = batch;
			while (at < next.size() && next[at] != at)
				at = next[at];
			// Short cuts for the next search.
			while (batch < next.size() && next[batch] != batch) {
				const uint32_t on = next[batch];
				next[batch] = at;
				batch = on;
			}
			return at;
		};
		ShareStart.assign(1, 0);
		for (const uint32_t o : order) {
			while (ShareStart.size() <= share[o])
				ShareStart.push_back(uint32_t(Batches.size()));
			const Link &link = Links[held[o]];
			const bool a = weights[link.A] != 0.0f, b = weights[link.B] != 0.0f;
			const uint32_t at =
				open(std::max({ShareStart.back(), a ? after[link.A] : 0, b ? after[link.B] : 0}));
			if (at == Batches.size()) {
				Batch batch{};
				for (int k = 0; k < 4; ++k) {
					batch.A[k] = batch.B[k] = n + share[o];
					batch.Weight[k] = 1.0f;
				}
				Batches.push_back(batch);
				if (!Dampings.empty()) Seconds.emplace_back();
				filled.push_back(0);
				next.push_back(at);
			}
			Batch &batch = Batches[at];
			const uint32_t k = filled[at]++;
			if (filled[at] == 4) next[at] = at + 1;
			batch.A[k] = link.A;
			batch.B[k] = link.B;
			batch.WeightA[k] = weights[link.A];
			batch.WeightB[k] = weights[link.B];
			batch.Weight[k] = batch.WeightA[k] + batch.WeightB[k];
			batch.Rest[k] = link.Rest;
			batch.Compliance[k] = link.Compliance;
			if (!Dampings.empty()) Seconds[at].V[k] = Dampings[held[o]];
			if (link.Kind == LinkKind::Tether) {
				batch.Tether[k] = 1;
				batch.AnyTether = true;
			}
			if (a) after[link.A] = at + 1;
			if (b) after[link.B] = at + 1;
		}
		ShareStart.resize(shares + 1, uint32_t(Batches.size()));
		Gammas.resize(Seconds.size());
		Pays = float(held.size()) >= LEAST_FILL * float(Batches.size());
	}

	void LinkBatches::Begin(float h) {
		const float h2 = h * h;
		for (Batch &batch : Batches) {
			if (h2 != H2) (Four::Load(batch.Compliance) / Four::Of(h2)).Store(batch.Alpha);
			Four::Of(0.0f).Store(batch.Lambda);
		}
		for (size_t b = 0; b < Seconds.size(); ++b)
			(Four::Load(Seconds[b].V) / Four::Of(h)).Store(Gammas[b].V);
		H2 = h2;
	}

	void LinkBatches::Pull(
		std::vector<Place4> &places,
		const std::vector<Place4> &previous,
		std::span<Batch> batches,
		std::span<const Lanes> gammas
	) {
		const Four zero = Four::Of(0.0f), one = Four::Of(1.0f), least = Four::Of(1e-9f),
				   back = Four::Of(-1.0f);
		for (size_t b = 0; b < batches.size(); ++b) {
			Batch &batch = batches[b];
			const Gather ends(places.data(), batch.A, batch.B);
			const Four length = Four::Sqrt(ends.Squared());
			const Four alpha = Four::Load(batch.Alpha), lambda = Four::Load(batch.Lambda);
			const Four c = length - Four::Load(batch.Rest);
			Four change;
			if (gammas.empty()) [[likely]]
				change = (c * back - alpha * lambda) / (Four::Load(batch.Weight) + alpha);
			else {
				// As `ParticleSystem::PullLinks` one by one: the dashpot against
				// the link's stretching since the substep began.
				const Gather before(previous.data(), batch.A, batch.B);
				const Four gamma = Four::Load(gammas[b].V);
				const Four stretching = ((ends.X - before.X) * ends.X + (ends.Y - before.Y) * ends.Y +
										 (ends.Z - before.Z) * ends.Z) /
										length;
				change = (c * back - alpha * lambda - gamma * stretching) /
						 ((one + gamma) * Four::Load(batch.Weight) + alpha);
			}
			if (batch.AnyTether) [[unlikely]] {
				float changes[4], lambdas[4];
				change.Store(changes);
				lambda.Store(lambdas);
				for (int k = 0; k < 4; ++k)
					if (batch.Tether[k] != 0)
						changes[k] = std::min(lambdas[k] + changes[k], 0.0f) - lambdas[k];
				change = Four::Load(changes);
			}
			change = Four::WhereOver(least, length, zero, change);
			(lambda + change).Store(batch.Lambda);
			const Four scale = Four::WhereOver(least, length, zero, change / length);
			// Pulling together is a negative change here.
			ends.Draw(
				places.data(),
				batch.A,
				batch.B,
				scale * back,
				Four::Load(batch.WeightA),
				Four::Load(batch.WeightB)
			);
		}
	}

	void LinkBatches::Tether(std::vector<Place4> &places, std::span<Batch> batches) {
		const Four zero = Four::Of(0.0f), least = Four::Of(1e-9f), back = Four::Of(-1.0f);
		for (Batch &batch : batches) {
			const Gather ends(places.data(), batch.A, batch.B);
			const Four squared = ends.Squared(), rest = Four::Load(batch.Rest);
			const Four lambda = Four::Load(batch.Lambda);
			// Most hang slack and have not pulled: nothing to do. The room is
			// for what the square root rounds.
			if ((Four::MaskUpTo(squared * Four::Of(1.00001f), rest * rest) & Four::MaskUpTo(zero, lambda)) ==
				15u)
				continue;
			const Four length = Four::Sqrt(squared);
			const Four c = length - rest;
			const Four total = AtMost(lambda + c * back / Four::Load(batch.Weight), zero);
			const Four change = Four::WhereOver(least, length, zero, total - lambda);
			(lambda + change).Store(batch.Lambda);
			const Four scale = Four::WhereOver(least, length, zero, change / length);
			ends.Draw(
				places.data(),
				batch.A,
				batch.B,
				scale * back,
				Four::Load(batch.WeightA),
				Four::Load(batch.WeightB)
			);
		}
	}

	void LinkBatches::Cap(std::vector<Place4> &places, std::span<Batch> batches) {
		const Four zero = Four::Of(0.0f), least = Four::Of(1e-9f), back = Four::Of(-1.0f);
		for (Batch &batch : batches) {
			const Gather ends(places.data(), batch.A, batch.B);
			const Four squared = ends.Squared(), rest = Four::Load(batch.Rest);
			const Four lambda = Four::Load(batch.Lambda);
			// As `Tether`: most are short of their knee and have not pulled.
			if ((Four::MaskUpTo(squared * Four::Of(1.00001f), rest * rest) & Four::MaskUpTo(zero, lambda)) ==
				15u)
				continue;
			const Four length = Four::Sqrt(squared);
			const Four c = length - rest;
			const Four alpha = Four::Load(batch.Alpha);
			// As `ParticleSystem::PullCaps` one by one.
			const Four total =
				AtMost(lambda + (c * back - alpha * lambda) / (Four::Load(batch.Weight) + alpha), zero);
			const Four change = Four::WhereOver(least, length, zero, total - lambda);
			(lambda + change).Store(batch.Lambda);
			const Four scale = Four::WhereOver(least, length, zero, change / length);
			ends.Draw(
				places.data(),
				batch.A,
				batch.B,
				scale * back,
				Four::Load(batch.WeightA),
				Four::Load(batch.WeightB)
			);
		}
	}

	void LinkBatches::BeginLimit(float limit, float room) {
		for (Batch &batch : Batches) {
			(Four::Load(batch.Rest) * Four::Of(1.0f + limit) + Four::Of(room)).Store(batch.Alpha);
			Four::Of(0.0f).Store(batch.Lambda);
		}
		// What `Begin` kept there is gone.
		H2 = 0.0f;
	}

	bool LinkBatches::Limit(std::vector<Place4> &places, float relax, float tolerance) {
		const Four zero = Four::Of(0.0f), one = Four::Of(1.0f), least = Four::Of(1e-9f);
		Four unsettled = zero;
		for (Batch &batch : Batches) {
			const Gather ends(places.data(), batch.A, batch.B);
			const Four squared = ends.Squared(), most = Four::Load(batch.Alpha);
			const Four before = Four::Load(batch.Lambda);
			// A link that neither pulls nor is past its longest is left alone.
			if ((Four::MaskUpTo(squared, most * most) & Four::MaskUpTo(before, zero)) == 15u) continue;
			const Four idle =
				Four::WhereUpTo(squared, most * most, Four::WhereUpTo(before, zero, one, zero), zero);
			const Four length = Four::Sqrt(squared);
			const Four left = Four::WhereOver(least, length, one, idle);
			const Four pull = AtLeast(zero, before + Four::Of(relax) * (length - most));
			const Four after = Four::WhereOver(left, zero, before, pull);
			const Four change = Four::WhereOver(left, zero, zero, pull - before);
			after.Store(batch.Lambda);
			unsettled = unsettled + Four::WhereUpTo(Four::Abs(change), Four::Of(tolerance) * most, zero, one);
			const Four scale =
				Four::WhereOver(left, zero, zero, change / (length * Four::Load(batch.Weight)));
			ends.Draw(
				places.data(), batch.A, batch.B, scale, Four::Load(batch.WeightA), Four::Load(batch.WeightB)
			);
		}
		float lanes[4];
		unsettled.Store(lanes);
		return lanes[0] + lanes[1] + lanes[2] + lanes[3] == 0.0f;
	}
}
