// See `NearLists.hpp`.

#include "NearLists.hpp"

#include "Four.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

namespace engine::deform::detail {

	namespace {
		// How far particles and colliders may move before their lists are made
		// again, as a share of the longest link: more makes lists longer, less
		// makes them oftener.
		constexpr float GIVE = 0.05f;
		// A path of length l may meet something this many times l from its end:
		// a face by FaceCrossing, a particle by the VBD search's reach.
		constexpr float PATH = 2.0f;
		// A collider up to this many of the longest link round that moves is
		// listed as a ball, which its turning does not spoil.
		constexpr float BALL = 3.0f;
		// One particle in this many may outrun the rest (torn scraps, a
		// corner a ball struck) without every list making room for it.
		constexpr size_t LOOSE = 32;

		// How far two turns are from each other, as a chord of the unit circle.
		float Chord(const glm::quat &a, const glm::quat &b) {
			const glm::quat by = a * glm::conjugate(b);
			return 2.0f * std::sqrt(by.x * by.x + by.y * by.y + by.z * by.z);
		}

		// Half the box round a shape in its own frame; a plane's is all that
		// lies under it.
		Vector3 HalfOf(const Collider &collider) {
			const Vector3 size(
				std::abs(collider.Size.X), std::abs(collider.Size.Y), std::abs(collider.Size.Z)
			);
			switch (collider.Shape) {
			case ColliderShape::Sphere:
				return {size.X, size.X, size.X};
			case ColliderShape::Capsule:
				return {size.X, size.X + size.Y, size.X};
			case ColliderShape::Box:
				return size;
			case ColliderShape::Plane:
				break;
			}
			return {INFINITY, 0.0f, INFINITY};
		}

		float FurthestAxis(const Vector3 &v) {
			return std::max({std::abs(v.X), std::abs(v.Y), std::abs(v.Z)});
		}

		// Whether every coordinate of `a` is within its own `room` of its place
		// in `b`; not when one is not finite.
		bool Within(std::span<const Vector3> a, std::span<const Vector3> b, std::span<const float> room) {
			static_assert(sizeof(Vector3) == 3 * sizeof(float));
			if (a.size() != b.size() || a.size() * 3 != room.size()) return false;
			if (a.empty()) return true;
			const float *p = &a[0].X, *q = &b[0].X;
			const Four one = Four::Of(1.0f), zero = Four::Of(0.0f);
			Four outside = zero;
			size_t k = 0;
			for (; k + 4 <= room.size(); k += 4)
				outside =
					outside +
					Four::WhereUpTo(
						Four::Abs(Four::Load(p + k) - Four::Load(q + k)), Four::Load(&room[k]), zero, one
					);
			float lanes[4];
			outside.Store(lanes);
			bool within = lanes[0] + lanes[1] + lanes[2] + lanes[3] == 0.0f;
			for (; k < room.size(); ++k)
				within = within && std::abs(p[k] - q[k]) <= room[k];
			return within;
		}
	}

	void NearLists::Reset(const ParticleSystem &system, size_t colliders, bool surface, bool searched) {
		System = &system;
		Surface = surface;
		Searched = searched;
		Stale = true;
		Entries.resize(colliders);
		for (Entry &entry : Entries)
			entry.Made = false;
		if (colliders == 0) return;
		const size_t n = system.Positions.size();
		Pairs.clear();
		Corners.clear();
		if (surface) {
			for (uint32_t l = 0; l < system.Links.size(); ++l) {
				const Link &link = system.Links[l];
				if (!link.Torn && link.Kind == LinkKind::Stretch) Pairs.push_back({l, link.A, link.B});
			}
			for (uint32_t f = 0; f < system.Faces.size(); ++f) {
				const auto &face = system.Faces[f];
				if (std::max({face[0], face[1], face[2]}) < n)
					Corners.push_back({f, face[0], face[1], face[2]});
			}
		}
		auto every = [](std::vector<uint32_t> &list, size_t count) {
			if (list.size() == count) return;
			list.resize(count);
			std::iota(list.begin(), list.end(), 0u);
		};
		every(Everything.Particles, n);
		every(Everything.Links, system.Links.size());
		every(Everything.Faces, system.Faces.size());
	}

	void NearLists::Follow(std::span<const Vector3> positions, std::span<const Vector3> previous) {
		Positions = positions;
		Previous = previous;
		if (Stale || Entries.empty()) return;
		Stale = !Within(Positions, Snapshot, Room) || !Within(Previous, Snapshot, Room);
	}

	void NearLists::Take() {
		const size_t n = Positions.size();
		Snapshot.assign(Positions.begin(), Positions.end());
		Loose.assign(n, 0);
		AnyLoose = false;
		// How far each has come on its furthest axis, and the most that all but
		// the few loose ones have.
		Came.resize(n);
		for (size_t i = 0; i < n; ++i)
			Came[i] = FurthestAxis(Previous[i] - Snapshot[i]);
		float most = 0.0f;
		for (const float came : Came)
			most = came <= most ? most : came;
		float usual = most;
		if (n >= LOOSE) {
			Sorted.assign(Came.begin(), Came.end());
			for (float &came : Sorted)
				if (!std::isfinite(came)) came = std::numeric_limits<float>::max();
			const auto place = Sorted.end() - std::ptrdiff_t(n / LOOSE) - 1;
			std::nth_element(Sorted.begin(), place, Sorted.end());
			usual = *place;
		}
		auto longest = [&]() {
			float squared = 0.0f;
			auto reach = [&](uint32_t a, uint32_t b) {
				if (!Loose[a] && !Loose[b])
					squared = std::max(squared, (Snapshot[a] - Snapshot[b]).MagnitudeSquared());
			};
			for (const Link &link : System->Links)
				if (!link.Torn && link.Kind == LinkKind::Stretch) reach(link.A, link.B);
			return std::sqrt(squared);
		};
		// Those at over three times the usual are loose, unless the room every
		// list has anyway holds them too. They may be far from their
		// neighbours, so they say nothing of how long a link is.
		const float room = 3.0f * usual;
		if (most > room)
			for (size_t i = 0; i < n; ++i) {
				Loose[i] = Came[i] <= room ? 0 : 1;
				AnyLoose = AnyLoose || Loose[i];
			}
		Longest = longest();
		if (AnyLoose && most <= 0.5f * GIVE * Longest) {
			Loose.assign(n, 0);
			AnyLoose = false;
			Longest = longest();
		}
		if (AnyLoose) most = room;
		// No point is further off than root three times its furthest coordinate.
		constexpr float DIAGONAL = 1.7321f;
		Give = std::max({GIVE * Longest, 2.0f * DIAGONAL * usual, DIAGONAL * most, 1e-4f});
		Room.resize(n * 3);
		Vector3 low(INFINITY, INFINITY, INFINITY), high = low * -1.0f;
		for (size_t i = 0; i < n; ++i) {
			const float within = Loose[i] ? INFINITY : Give / DIAGONAL;
			Room[i * 3] = Room[i * 3 + 1] = Room[i * 3 + 2] = within;
			if (Loose[i]) continue;
			const Vector3 &p = Snapshot[i];
			low = Vector3(std::min(low.X, p.X), std::min(low.Y, p.Y), std::min(low.Z, p.Z));
			high = Vector3(std::max(high.X, p.X), std::max(high.Y, p.Y), std::max(high.Z, p.Z));
		}
		Middle = (low + high) * 0.5f;
		Half = (high - low) * 0.5f;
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
			const bool turned = entry.Shaped ? Chord(place.End.Turn, entry.Facing) > entry.Turn ||
												   Chord(place.Start.Turn, entry.Facing) > entry.Turn
											 : Chord(place.End.Turn, place.Start.Turn) > entry.Turn;
			if (grow <= entry.Grow && now.MagnitudeSquared() <= entry.Give * entry.Give &&
				was.MagnitudeSquared() <= entry.Give * entry.Give && !turned)
				return entry.Lists;
		}
		Make(entry, collider, place, grow, pushed);
		return entry.All ? Everything : entry.Lists;
	}

	void NearLists::Codes(const Frame &frame, float clear, std::vector<uint8_t> &codes) const {
		const size_t n = Snapshot.size();
		codes.resize(n + 3);
		const Vector3 far = frame.Half + Vector3(clear, clear, clear);
		const Four x = Four::Of(frame.Centre.X), y = Four::Of(frame.Centre.Y), z = Four::Of(frame.Centre.Z);
		const Four zero = Four::Of(0.0f);
		Four axes[3][3];
		for (int c = 0; c < 3; ++c) {
			axes[c][0] = Four::Of(frame.Axes[c].X);
			axes[c][1] = Four::Of(frame.Axes[c].Y);
			axes[c][2] = Four::Of(frame.Axes[c].Z);
		}
		const Four over[3] = {Four::Of(far.X), Four::Of(far.Y), Four::Of(far.Z)};
		const Four under[3] = {
			Four::Of(-far.X), frame.Open ? Four::Of(-INFINITY) : Four::Of(-far.Y), Four::Of(-far.Z)
		};
		for (size_t i = 0; i < n; i += 4) {
			const Vector3 &a = Snapshot[i], &b = Snapshot[std::min(i + 1, n - 1)],
						  &c = Snapshot[std::min(i + 2, n - 1)], &d = Snapshot[std::min(i + 3, n - 1)];
			const Four px = Four::From(a.X, b.X, c.X, d.X) - x, py = Four::From(a.Y, b.Y, c.Y, d.Y) - y,
					   pz = Four::From(a.Z, b.Z, c.Z, d.Z) - z;
			Four sum = zero;
			for (int axis = 0; axis < 3; ++axis) {
				const Four at = px * axes[axis][0] + py * axes[axis][1] + pz * axes[axis][2];
				sum = sum + Four::WhereOver(at, over[axis], Four::Of(float(1 << axis)), zero) +
					  Four::WhereOver(under[axis], at, Four::Of(float(8 << axis)), zero);
			}
			float lanes[4];
			sum.Store(lanes);
			for (int k = 0; k < 4; ++k)
				codes[i + size_t(k)] = uint8_t(lanes[k]);
		}
		for (size_t i = 0; i < n; ++i)
			if (Loose[i]) codes[i] = 0;
	}

	bool NearLists::Apart(const Frame &frame, float clear) const {
		const Vector3 from = Middle - frame.Centre;
		for (int c = 0; c < 3; ++c) {
			const Vector3 &axis = frame.Axes[c];
			const float at = from.Dot(axis), half = std::abs(axis.X) * Half.X + std::abs(axis.Y) * Half.Y +
													std::abs(axis.Z) * Half.Z;
			const float far = (c == 0 ? frame.Half.X : c == 1 ? frame.Half.Y : frame.Half.Z) + clear;
			if (at - half > far || (at + half < -far && !(frame.Open && c == 1))) return true;
		}
		return false;
	}

	void NearLists::Make(
		Entry &entry, const Collider &collider, const Place &place, float grow, std::span<const float> pushed
	) {
		++Builds;
		entry.Made = true;
		entry.Grow = grow;
		entry.Centre = place.End.Position + place.Shove;
		entry.Facing = place.End.Turn;
		const float carried = ParticleLength(place.Start.Position + place.StartShove - entry.Centre);
		const float chord = Chord(place.End.Turn, place.Start.Turn);
		const bool fixed = !collider.From && collider.Mass <= 0.0f && carried == 0.0f && chord == 0.0f;
		entry.Give = fixed ? 0.0f : std::max(GIVE * Longest, 1.5f * carried);
		const float give = (Give + entry.Give) * 1.01f, skin = std::abs(grow);
		const float furthest = ParticleLength(Middle - entry.Centre) + ParticleLength(Half);
		const float rounding = 1e-4f * (furthest + give + FurthestAxis(entry.Centre)) + 1e-4f;
		const float shape = ShapeReach(collider.Shape, collider.Size, 0.0f);

		// What is further than this from the box round the shape cannot touch:
		// particles, links and faces, as the list is made.
		float particles = 0.0f, links = 0.0f, faces = 0.0f;
		Frame frame;
		frame.Centre = entry.Centre;
		entry.Turn = std::max(0.02f, 1.5f * chord);
		const float left = 1.0f - 2.0f * PATH * entry.Turn;
		entry.Shaped = fixed || !(shape <= BALL * Longest) || left < 0.5f;
		if (entry.Shaped) {
			// In the collider's frame no particle is ever `off` from where it
			// was as the list was made, the collider's turn included, so its
			// path there is at most twice that.
			entry.Turn = fixed ? 0.0f : std::max(1.5f * chord, entry.Give / std::max(furthest, Longest));
			const float off = (give + entry.Turn * (furthest + give)) * 1.01f;
			links = skin + off + rounding;
			faces = std::max(skin, 2.0f * PATH * off) + off + rounding;
			particles = Searched ? skin + (1.0f + 2.0f * PATH) * off + rounding : links;
			const glm::mat3 turn = glm::mat3_cast(place.End.Turn);
			for (int c = 0; c < 3; ++c)
				frame.Axes[c] = Vector3(turn[c].x, turn[c].y, turn[c].z);
			frame.Half = HalfOf(collider);
			frame.Open = collider.Shape == ColliderShape::Plane;
		} else {
			// A path d from the centre is at most 2 give + Turn d long in the
			// collider's frame, and what it lets touch is no further out than
			// `faces` and a face's own size.
			links = skin + give + rounding;
			faces = (skin + give * (1.0f + 2.0f * PATH) + PATH * entry.Turn * (shape + 2.0f * Longest)) /
						left * 1.01f +
					rounding;
			particles = Searched ? faces : links;
			frame.Half = Vector3(shape, shape, shape);
		}
		entry.All = !std::isfinite(faces) || !std::isfinite(furthest);
		if (entry.All) return;
		Gather(entry.Lists, frame, particles, links, faces, pushed);
	}

	void NearLists::Gather(
		Near &lists,
		const Frame &frame,
		float particles,
		float links,
		float faces,
		std::span<const float> pushed
	) {
		const size_t n = Snapshot.size();
		lists.Particles.clear();
		lists.Links.clear();
		lists.Faces.clear();
		const bool surface = Surface && !(Pairs.empty() && Corners.empty());
		const bool apart = Apart(frame, surface ? std::max(particles, faces) : particles);
		if (apart && pushed.empty() && !AnyLoose) return;
		Codes(frame, particles, ParticleCodes);
		for (size_t i = 0; i < pushed.size(); ++i)
			if (pushed[i] != 0.0f) ParticleCodes[i] = 0;
		// A link or face is clear when all of it is past one face of the box.
		// What it has for ends is listed with it.
		if (surface && !(apart && !AnyLoose)) {
			Codes(frame, links, LinkCodes);
			lists.Links.resize(Pairs.size());
			size_t count = 0;
			for (const auto &[l, a, b] : Pairs) {
				lists.Links[count] = l;
				if ((LinkCodes[a] & LinkCodes[b]) != 0) continue;
				++count;
				ParticleCodes[a] = ParticleCodes[b] = 0;
			}
			lists.Links.resize(count);
			Codes(frame, faces, LinkCodes);
			lists.Faces.resize(Corners.size());
			count = 0;
			for (const auto &[f, a, b, c] : Corners) {
				lists.Faces[count] = f;
				if ((LinkCodes[a] & LinkCodes[b] & LinkCodes[c]) != 0) continue;
				++count;
				ParticleCodes[a] = ParticleCodes[b] = ParticleCodes[c] = 0;
			}
			lists.Faces.resize(count);
		}
		lists.Particles.resize(n);
		size_t count = 0;
		for (uint32_t i = 0; i < n; ++i) {
			lists.Particles[count] = i;
			count += ParticleCodes[i] == 0 ? 1 : 0;
		}
		lists.Particles.resize(count);
	}
}
