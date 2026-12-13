// See `NearLists.hpp`.

#include "NearLists.hpp"

#include "LinkSearch.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace engine::deform::detail {

	namespace {
		// How far particles and colliders may move before their lists are made
		// again, as a share of the longest link: more makes lists longer, less
		// makes them oftener.
		constexpr float GIVE = 0.05f;
		// A path of length l may meet something this many times l from its end
		// (the VBD search reaches twice a particle's path from where it began).
		constexpr float PATH = 3.0f;

		// The largest coordinate any point of `a` is off its place in `b`;
		// NaN or infinite when one is not finite.
		float FurthestOff(std::span<const Vector3> a, std::span<const Vector3> b) {
			static_assert(sizeof(Vector3) == 3 * sizeof(float));
			const size_t floats = std::min(a.size(), b.size()) * 3;
			if (floats == 0) return 0.0f;
			const float *p = &a[0].X, *q = &b[0].X;
			Four most = Four::Of(0.0f), sum = most;
			size_t k = 0;
			for (; k + 4 <= floats; k += 4) {
				const Four off = Four::Abs(Four::Load(p + k) - Four::Load(q + k));
				most = Four::Max(most, off);
				sum = sum + off;
			}
			float lanes[4], sums[4];
			most.Store(lanes);
			sum.Store(sums);
			float furthest = std::max({lanes[0], lanes[1], lanes[2], lanes[3]});
			float total = sums[0] + sums[1] + sums[2] + sums[3];
			for (; k < floats; ++k) {
				furthest = std::max(furthest, std::abs(p[k] - q[k]));
				total += std::abs(p[k] - q[k]);
			}
			// A maximum may drop a NaN; a sum never does.
			return std::isfinite(total) ? furthest : total;
		}

		// Lists the indices `first(k)` gives for k below `count` by that index.
		template <typename First>
		void Bucket(
			size_t particles,
			size_t count,
			First &&first,
			std::vector<uint32_t> &start,
			std::vector<uint32_t> &items
		) {
			start.assign(particles + 1, 0);
			for (size_t k = 0; k < count; ++k)
				if (const uint32_t p = first(k); p < particles) ++start[p + 1];
			for (size_t p = 0; p < particles; ++p)
				start[p + 1] += start[p];
			items.resize(start[particles]);
			std::vector<uint32_t> fill(start.begin(), start.end() - 1);
			for (size_t k = 0; k < count; ++k)
				if (const uint32_t p = first(k); p < particles) items[fill[p]++] = uint32_t(k);
		}
	}

	void NearLists::Reset(const ParticleSystem &system, size_t colliders) {
		System = &system;
		Stale = true;
		Entries.resize(colliders);
		for (Entry &entry : Entries)
			entry.Made = false;
		if (colliders == 0) return;
		const size_t n = system.Positions.size();
		Bucket(
			n,
			system.Links.size(),
			[&](size_t l) {
				const Link &link = system.Links[l];
				return link.Torn || link.Kind != LinkKind::Stretch ? UINT32_MAX : link.A;
			},
			LinkStart,
			LinkItems
		);
		Bucket(n, system.Faces.size(), [&](size_t f) { return system.Faces[f][0]; }, FaceStart, FaceItems);
		auto every = [](std::vector<uint32_t> &list, size_t count) {
			if (list.size() == count) return;
			list.resize(count);
			std::iota(list.begin(), list.end(), 0u);
		};
		every(Everything.Particles, n);
		every(Everything.Links, system.Links.size());
		every(Everything.Faces, system.Faces.size());
		Listed.assign(n, 0);
	}

	void NearLists::Follow(std::span<const Vector3> positions, std::span<const Vector3> previous) {
		Positions = positions;
		Previous = previous;
		if (Stale || Entries.empty()) return;
		// No point is further off than root three times its furthest coordinate.
		constexpr float DIAGONAL = 1.7321f;
		Stale = !(FurthestOff(Positions, Snapshot) * DIAGONAL <= Give) ||
				!(FurthestOff(Previous, Snapshot) * DIAGONAL <= Give);
	}

	void NearLists::Take() {
		Snapshot.assign(Positions.begin(), Positions.end());
		Longest = 0.0f;
		auto reach = [&](uint32_t a, uint32_t b) {
			Longest = std::max(Longest, (Snapshot[a] - Snapshot[b]).MagnitudeSquared());
		};
		for (const uint32_t l : LinkItems)
			reach(System->Links[l].A, System->Links[l].B);
		for (const auto &face : System->Faces) {
			if (std::max({face[0], face[1], face[2]}) >= Snapshot.size()) continue;
			reach(face[0], face[1]);
			reach(face[1], face[2]);
			reach(face[2], face[0]);
		}
		Longest = std::sqrt(Longest);
		Give = std::max({GIVE * Longest, 2.0f * FurthestOff(Previous, Snapshot), 1e-4f});
		Vector3 low = Snapshot.empty() ? Vector3() : Snapshot[0], high = low;
		for (const Vector3 &p : Snapshot) {
			low = Vector3(std::min(low.X, p.X), std::min(low.Y, p.Y), std::min(low.Z, p.Z));
			high = Vector3(std::max(high.X, p.X), std::max(high.Y, p.Y), std::max(high.Z, p.Z));
		}
		Extent = 0.5f * ParticleLength(high - low);
		for (Entry &entry : Entries)
			entry.Made = false;
		Stale = false;
	}

	const Near &NearLists::Of(
		size_t c, const Collider &collider, const Place &place, float grow, std::span<const float> pushed
	) {
		if (Stale) Take();
		Entry &entry = Entries[c];
		if (entry.Made) {
			if (entry.All) return Everything;
			const Vector3 now = place.End.Position + place.Shove - entry.Centre,
						  was = place.Start.Position + place.StartShove - entry.Centre;
			const glm::quat turn = place.End.Turn * place.Start.Back;
			if (grow <= entry.Grow && now.MagnitudeSquared() <= entry.Give * entry.Give &&
				was.MagnitudeSquared() <= entry.Give * entry.Give &&
				4.0f * (turn.x * turn.x + turn.y * turn.y + turn.z * turn.z) <= entry.Turn * entry.Turn)
				return entry.Lists;
		}
		Make(entry, collider, place, grow, pushed);
		return entry.All ? Everything : entry.Lists;
	}

	void NearLists::Make(
		Entry &entry, const Collider &collider, const Place &place, float grow, std::span<const float> pushed
	) {
		++Builds;
		entry.Made = true;
		entry.Grow = grow;
		entry.Centre = place.End.Position + place.Shove;
		const float carried = ParticleLength(place.Start.Position + place.StartShove - entry.Centre);
		const glm::quat turn = place.End.Turn * place.Start.Back;
		const float chord = 2.0f * std::sqrt(turn.x * turn.x + turn.y * turn.y + turn.z * turn.z);
		entry.Give = std::max(GIVE * Longest, 1.5f * carried);
		entry.Turn = std::max(0.02f, 1.5f * chord);
		const float shape = ShapeReach(collider.Shape, collider.Size, std::abs(grow));
		// With `give` between the two, a particle d from the centre as the list
		// is made is at least d - give from it later, and its path in the
		// collider's frame is at most 2 give + Turn (d + give) long. So it
		// cannot touch from past `core`.
		const float give = (Give + entry.Give) * 1.01f;
		const float left = 1.0f - PATH * entry.Turn;
		const float core =
			(shape + give * (1.0f + PATH * (2.0f + entry.Turn))) / std::max(left, 1e-3f) * 1.001f + 1e-4f;
		// What a link or face that can touch has for ends.
		const float wide = core + Longest + 2.0f * give;
		entry.All = !(left > 0.3f) || !(wide < Extent);
		if (entry.All) return;

		Near &lists = entry.Lists;
		lists.Particles.clear();
		lists.Links.clear();
		lists.Faces.clear();
		for (uint32_t i = 0; i < Snapshot.size(); ++i) {
			if ((Snapshot[i] - entry.Centre).MagnitudeSquared() > wide * wide &&
				(pushed.empty() || pushed[i] == 0.0f))
				continue;
			lists.Particles.push_back(i);
			Listed[i] = Builds;
		}
		auto within = [&](const Vector3 &middle, float half) {
			const float far = shape + half + 4.0f * give;
			return !((middle - entry.Centre).MagnitudeSquared() > far * far);
		};
		for (const uint32_t i : lists.Particles) {
			for (uint32_t k = LinkStart[i]; k < LinkStart[i + 1]; ++k) {
				const Link &link = System->Links[LinkItems[k]];
				if (Listed[link.B] != Builds) continue;
				const Vector3 &a = Snapshot[link.A], &b = Snapshot[link.B];
				if (within((a + b) * 0.5f, ParticleLength(b - a) * 0.5f)) lists.Links.push_back(LinkItems[k]);
			}
			for (uint32_t k = FaceStart[i]; k < FaceStart[i + 1]; ++k) {
				const auto &face = System->Faces[FaceItems[k]];
				if (face[1] >= Listed.size() || face[2] >= Listed.size()) continue;
				if (Listed[face[1]] != Builds || Listed[face[2]] != Builds) continue;
				const Vector3 &a = Snapshot[face[0]], &b = Snapshot[face[1]], &c = Snapshot[face[2]];
				const Vector3 middle = (a + b + c) / 3.0f;
				const float half = std::sqrt(
					std::max(
						{(a - middle).MagnitudeSquared(),
						 (b - middle).MagnitudeSquared(),
						 (c - middle).MagnitudeSquared()}
					)
				);
				if (within(middle, half)) lists.Faces.push_back(FaceItems[k]);
			}
		}
		std::sort(lists.Links.begin(), lists.Links.end());
		std::sort(lists.Faces.begin(), lists.Faces.end());
	}
}
