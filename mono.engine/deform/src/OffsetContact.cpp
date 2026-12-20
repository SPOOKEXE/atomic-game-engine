// Offset geometric contact for a particle system's own surface (Chen, Hsu,
// Liu, Macklin, Yang and Yuksel 2025, "Offset Geometric Contact"), for the VBD
// solver.
//
// The surface is thickened by a radius along each feature's own direction: a
// prism over each face, a cut cylinder round each edge, a cut ball round each
// corner. A particle touches the one feature it is nearest within that
// radius, and is pushed straight away from it, so contact is always square to
// the surface and never sideways along it. Two edges crossing near each other
// touch where both are nearest at points inside them.
//
// Features built within the radius of each other (a fine mesh's own
// neighbours, when the radius is more than its spacing) are left to the links
// that join them, as XPBD's particle self collision leaves them.
//
// What keeps the surface from passing through itself is the bound: each
// particle may move only 0.45 of how near the nearest feature that is not its
// own is (to its point, its edges and its faces), before contact is searched
// again. Two features then cannot close the gap between them in one search,
// however they move, so no line search for the time of impact is needed.
//
// Found by a grid of faces and of edges, filled by counting sort in index
// order and visited in index order, so the contacts and bounds are the same
// on every run.

#include "Descent.hpp"
#include "Four.hpp"
#include "ParticleGeometry.hpp"

#include <engine/core/math/Segments.hpp>
#include <engine/core/math/Triangles.hpp>
#include <engine/parallel/Jobs.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>

namespace engine::deform::detail {

	namespace {
		namespace segments = core::math::segments;
		namespace triangles = core::math::triangles;

		// OGC's gamma_p: the share of the nearest gap a particle may close
		// before contact is searched again. Under a half, so two features
		// closing on each other still leave a gap.
		constexpr float BOUND_SHARE = 0.45f;
		// Feature types in a self contact's key.
		constexpr uint32_t FEATURE_FACE = 0u << 30;
		constexpr uint32_t FEATURE_EDGE = 1u << 30;
		constexpr uint32_t FEATURE_CORNER = 2u << 30;
		// Particles or edges a search hands a worker at once. ClothBench's
		// wring, replayed: 15.0 ms a step in one pass, 4.59 in shares of 32,
		// 4.57 of 16, 5.40 of 64, every answer the same.
		constexpr size_t SEARCH_SHARE = 32;
		// Shares below which a search runs inline. A share is 32 grid walks,
		// work of the size Jobs::For's `minimum` is for, not one cheap row.
		constexpr size_t SEARCH_MINIMUM = 4;

		// The features one item's walk of the grid has met, kept per thread:
		// each walk marks with a stamp of its own, so none clears what the
		// last left. A feature listed in two cells is met once a walk.
		struct SeenMarks {
			std::vector<uint32_t> Marks;
			uint32_t Stamp = 0;

			// Starts the next walk over `features` features.
			void Next(size_t features) {
				if (Marks.size() < features) Marks.resize(features, 0);
				if (++Stamp == 0) {
					std::fill(Marks.begin(), Marks.end(), 0u);
					Stamp = 1;
				}
			}

			// Whether this walk met `feature` already; marks it met.
			bool Met(uint32_t feature) {
				if (Marks[feature] == Stamp) return true;
				Marks[feature] = Stamp;
				return false;
			}
		};

		SeenMarks &ThreadSeen() {
			static thread_local SeenMarks seen;
			return seen;
		}

		uint64_t SurfaceSignatureOf(const ParticleSystem &system) {
			uint64_t hash = 1469598103934665603ull;
			auto mix = [&](uint64_t value) { hash = (hash ^ value) * 1099511628211ull; };
			mix(system.Count());
			mix(system.Faces.size());
			for (const auto &face : system.Faces)
				mix(uint64_t(face[0]) << 42 ^ uint64_t(face[1]) << 21 ^ face[2]);
			return hash;
		}

		// Counting-sorted lists in index order: for each of `count` items, its
		// entries of `owners` (each entry's owner listed per item `pairs`).
		void ListsByOwner(
			size_t count,
			const std::vector<std::pair<uint32_t, uint32_t>> &pairs,
			std::vector<uint32_t> &start,
			std::vector<uint32_t> &items
		) {
			start.assign(count + 1, 0);
			for (const auto &[owner, item] : pairs)
				++start[owner + 1];
			for (size_t i = 0; i < count; ++i)
				start[i + 1] += start[i];
			items.resize(start[count]);
			std::vector<uint32_t> fill(start.begin(), start.end() - 1);
			for (const auto &[owner, item] : pairs)
				items[fill[owner]++] = item;
		}

		struct OffsetBox {
			Vector3 Low, High;
		};

		OffsetBox BoxOf(std::initializer_list<Vector3> points) {
			OffsetBox box{*points.begin(), *points.begin()};
			for (const Vector3 &p : points) {
				box.Low =
					Vector3(std::min(box.Low.X, p.X), std::min(box.Low.Y, p.Y), std::min(box.Low.Z, p.Z));
				box.High =
					Vector3(std::max(box.High.X, p.X), std::max(box.High.Y, p.Y), std::max(box.High.Z, p.Z));
			}
			return box;
		}

		// A grid of points (each face's or edge's centre) by cell of `Cell`,
		// hashed into buckets: bucket b holds Items[Start[b]] up to
		// Items[Start[b + 1]], in index order. `Boxes` holds their boxes in the
		// same order, each side of them a run of its own, to test four at once.
		struct OffsetGrid {
			float Cell = 1.0f;
			uint32_t Buckets = 64;
			std::vector<uint32_t> *Start = nullptr;
			std::vector<uint32_t> *Items = nullptr;
			std::vector<float> *Boxes = nullptr;
			size_t Run = 0;

			int64_t CellOf(float value) const {
				// Rounded down by hand: `std::floor` is a call on targets
				// without an instruction for it.
				const float at = value / Cell;
				const int64_t toward = int64_t(at);
				return toward - (float(toward) > at ? 1 : 0);
			}

			uint32_t BucketOf(int64_t x, int64_t y, int64_t z) const {
				const uint64_t h =
					uint64_t(x) * 73856093ull ^ uint64_t(y) * 19349663ull ^ uint64_t(z) * 83492791ull;
				return uint32_t(h & (Buckets - 1));
			}

			uint32_t BucketAt(const Vector3 &p) const {
				return BucketOf(CellOf(p.X), CellOf(p.Y), CellOf(p.Z));
			}

			// Each item whose box meets `box`, out of the cells within `reach`
			// of `p` (one may come twice when two cells share a bucket).
			template <typename Visit>
			void EachMeeting(const OffsetBox &box, const Vector3 &p, float reach, Visit &&visit) const {
				const Four lowX = Four::Of(box.Low.X), lowY = Four::Of(box.Low.Y), lowZ = Four::Of(box.Low.Z);
				const Four highX = Four::Of(box.High.X), highY = Four::Of(box.High.Y),
						   highZ = Four::Of(box.High.Z);
				const float *sides = Boxes->data();
				auto walk = [&](uint32_t bucket) {
					const uint32_t end = (*Start)[bucket + 1];
					for (uint32_t k = (*Start)[bucket]; k < end; k += 4) {
						const float *at = sides + k;
						uint32_t meets = Four::MaskUpTo(Four::Load(at), highX) &
										 Four::MaskUpTo(lowX, Four::Load(at + Run * 3)) &
										 Four::MaskUpTo(Four::Load(at + Run), highY) &
										 Four::MaskUpTo(lowY, Four::Load(at + Run * 4)) &
										 Four::MaskUpTo(Four::Load(at + Run * 2), highZ) &
										 Four::MaskUpTo(lowZ, Four::Load(at + Run * 5));
						if (end - k < 4) meets &= (1u << (end - k)) - 1u;
						for (; meets != 0; meets &= meets - 1)
							visit((*Items)[k + uint32_t(std::countr_zero(meets))]);
					}
				};
				for (int64_t x = CellOf(p.X - reach); x <= CellOf(p.X + reach); ++x)
					for (int64_t y = CellOf(p.Y - reach); y <= CellOf(p.Y + reach); ++y)
						for (int64_t z = CellOf(p.Z - reach); z <= CellOf(p.Z + reach); ++z)
							walk(BucketOf(x, y, z));
			}

			// Each box is kept `below` lower and `above` higher than it is.
			void Fill(
				const std::vector<Vector3> &centres,
				const std::vector<OffsetBox> &boxes,
				const std::vector<uint8_t> &alive,
				float below,
				float above
			) {
				size_t entries = 0;
				for (size_t i = 0; i < centres.size(); ++i)
					entries += alive[i] ? 1 : 0;
				Buckets = 64;
				while (Buckets < entries * 2)
					Buckets <<= 1;
				Start->assign(Buckets + 1, 0);
				for (size_t i = 0; i < centres.size(); ++i)
					if (alive[i]) ++(*Start)[BucketAt(centres[i]) + 1];
				for (uint32_t b = 0; b < Buckets; ++b)
					(*Start)[b + 1] += (*Start)[b];
				Items->resize(entries);
				std::vector<uint32_t> fill(Start->begin(), Start->end() - 1);
				for (uint32_t i = 0; i < centres.size(); ++i)
					if (alive[i]) (*Items)[fill[BucketAt(centres[i])]++] = i;
				// Three more places, so the last four may be read whole.
				Run = entries + 3;
				Boxes->assign(Run * 6, 0.0f);
				for (size_t k = 0; k < entries; ++k) {
					const OffsetBox &box = boxes[(*Items)[k]];
					float *at = Boxes->data() + k;
					at[0] = box.Low.X - below, at[Run] = box.Low.Y - below, at[Run * 2] = box.Low.Z - below;
					at[Run * 3] = box.High.X + above, at[Run * 4] = box.High.Y + above,
							 at[Run * 5] = box.High.Z + above;
				}
			}
		};

		// A particle's candidate feature before duplicates are dropped.
		struct OffsetCandidate {
			uint32_t Key = 0;
			uint8_t Count = 0;
			uint32_t Corners[3] = {};
			Vector3 Normal;
		};
	}

	void PrepareSurface(const ParticleSystem &system, std::span<const uint8_t> whole, Descent &state) {
		const uint64_t signature = SurfaceSignatureOf(system);
		const auto &faces = system.Faces;
		if (signature != state.SurfaceSignature) {
			state.SurfaceSignature = signature;
			const size_t n = system.Count();
			std::map<std::pair<uint32_t, uint32_t>, uint32_t> edgeOf;
			state.Edges.clear();
			state.EdgeFaces.clear();
			std::vector<std::pair<uint32_t, uint32_t>> particleFaces, particleEdges;
			for (uint32_t f = 0; f < faces.size(); ++f) {
				const auto &face = faces[f];
				if (face[0] >= n || face[1] >= n || face[2] >= n || face[0] == face[1] ||
					face[1] == face[2] || face[0] == face[2])
					continue;
				for (int k = 0; k < 3; ++k) {
					const uint32_t a = face[size_t(k)], b = face[size_t((k + 1) % 3)];
					const auto key = std::pair(std::min(a, b), std::max(a, b));
					const auto [edge, added] = edgeOf.emplace(key, uint32_t(state.Edges.size()));
					if (added) {
						state.Edges.push_back({key.first, key.second});
						state.EdgeFaces.push_back({f, UINT32_MAX});
					} else if (state.EdgeFaces[edge->second][1] == UINT32_MAX) {
						state.EdgeFaces[edge->second][1] = f;
					}
					particleFaces.push_back({a, f});
				}
			}
			for (uint32_t e = 0; e < state.Edges.size(); ++e) {
				particleEdges.push_back({state.Edges[e][0], e});
				particleEdges.push_back({state.Edges[e][1], e});
			}
			ListsByOwner(n, particleFaces, state.FaceStart, state.FaceItems);
			ListsByOwner(n, particleEdges, state.EdgeStart, state.EdgeItems);
		}
		// A face holds while every link along its edges does; an edge while a
		// face beside it holds.
		state.FaceAlive.assign(faces.size(), 0);
		for (size_t f = 0; f < faces.size(); ++f) {
			const auto &face = faces[f];
			const bool proper = face[0] != face[1] && face[1] != face[2] && face[0] != face[2] &&
								face[0] < system.Count() && face[1] < system.Count() &&
								face[2] < system.Count();
			state.FaceAlive[f] = proper && (whole.empty() || whole[f]) ? 1 : 0;
		}
		state.EdgeAlive.assign(state.Edges.size(), 0);
		for (size_t e = 0; e < state.Edges.size(); ++e) {
			const auto &[a, b] = state.EdgeFaces[e];
			state.EdgeAlive[e] = (state.FaceAlive[a] || (b != UINT32_MAX && state.FaceAlive[b])) ? 1 : 0;
		}
	}

	void FindSelfContacts(
		const ParticleSystem &system,
		std::span<const float> weights,
		Descent &state,
		float radius,
		float query,
		float friction
	) {
		const size_t n = system.Count();
		const auto &positions = system.Positions;
		const auto &faces = system.Faces;
		const auto &edges = state.Edges;
		const auto &rests = system.RestPositions;
		// Pairs of two pieces meet however close they were built
		// (cloth-pieces.md PS6); with no pieces found, all is one.
		const auto &pieces = system.Pieces;
		auto onePiece = [&](uint32_t a, uint32_t b) { return pieces.empty() || pieces[a] == pieces[b]; };
		state.NearestParticle.assign(n, query);
		state.NearestFace.assign(faces.size(), query);
		state.NearestEdge.assign(edges.size(), query);

		// Each face and edge by its centre, and how far its corners reach from
		// it at most, so a search round a point need only reach that much
		// further than the query.
		std::vector<OffsetBox> faceBoxes(faces.size()), edgeBoxes(edges.size());
		std::vector<Vector3> faceCentres(faces.size()), edgeCentres(edges.size());
		float faceReach = 0.0f, edgeReach = 0.0f;
		size_t alive = 0;
		for (size_t f = 0; f < faces.size(); ++f) {
			if (!state.FaceAlive[f]) continue;
			const auto &face = faces[f];
			const Vector3 &a = positions[face[0]], &b = positions[face[1]], &c = positions[face[2]];
			faceBoxes[f] = BoxOf({a, b, c});
			faceCentres[f] = (a + b + c) / 3.0f;
			for (const Vector3 *corner : {&a, &b, &c})
				faceReach = std::max(faceReach, ParticleLength(*corner - faceCentres[f]));
			++alive;
		}
		for (size_t e = 0; e < edges.size(); ++e) {
			if (!state.EdgeAlive[e]) continue;
			const Vector3 &a = positions[edges[e][0]], &b = positions[edges[e][1]];
			edgeBoxes[e] = BoxOf({a, b});
			edgeCentres[e] = (a + b) * 0.5f;
			edgeReach = std::max(edgeReach, ParticleLength(b - a) * 0.5f);
		}
		if (alive == 0) return;
		OffsetGrid grid;
		grid.Start = &state.CellStart;
		grid.Items = &state.CellItems;
		grid.Boxes = &state.CellBoxes;

		// Runs `each` over `count` items in shares of SEARCH_SHARE, side by
		// side, then keeps the nearest gap any share found to each of
		// `nearest` and appends the shares' contacts in order: what one pass
		// over the items in order finds.
		using Share = Descent::SearchShare;
		auto inShares = [&](size_t count, std::vector<float> &nearest, const auto &each) {
			const size_t shares = (count + SEARCH_SHARE - 1) / SEARCH_SHARE;
			if (state.Shares.size() < shares) state.Shares.resize(shares);
			parallel::Jobs::For(
				shares,
				1,
				[&](size_t begin, size_t end) {
					std::vector<OffsetCandidate> candidates;
					SeenMarks &seen = ThreadSeen();
					for (size_t k = begin; k < end; ++k) {
						Share &share = state.Shares[k];
						share.Nearest.clear();
						share.Touches.clear();
						for (size_t i = k * SEARCH_SHARE; i < std::min(count, (k + 1) * SEARCH_SHARE); ++i) {
							seen.Next(nearest.size());
							each(uint32_t(i), share, seen, candidates);
						}
					}
				},
				SEARCH_MINIMUM
			);
			for (size_t k = 0; k < shares; ++k) {
				const Share &share = state.Shares[k];
				for (const auto &[i, gap] : share.Nearest)
					nearest[i] = std::min(nearest[i], gap);
				state.Touches.insert(state.Touches.end(), share.Touches.begin(), share.Touches.end());
			}
		};

		// Particle against face, edge and corner.
		grid.Cell = query + faceReach;
		grid.Fill(faceCentres, faceBoxes, state.FaceAlive, query, query);
		auto holds = [&](uint32_t p) { return weights[p] > 0.0f; };
		// A dropped particle is out of the cloth, not an immovable obstacle;
		// its faces and edges, all torn, are none. A sleeping one meets
		// nothing until a step finds a piece near it, which wakes it.
		const std::vector<uint8_t> &dropped = system.Dropped;
		const std::vector<uint8_t> &asleep = system.Asleep;
		inShares(
			n,
			state.NearestFace,
			[&](uint32_t v, Share &share, SeenMarks &seen, std::vector<OffsetCandidate> &candidates) {
				if ((!dropped.empty() && dropped[v]) || (!asleep.empty() && asleep[v])) [[unlikely]]
					return;
				const Vector3 &x = positions[v];
				candidates.clear();
				grid.EachMeeting({x, x}, x, query + faceReach, [&](uint32_t f) {
					if (seen.Met(f)) return;
					const auto &face = faces[f];
					if (face[0] == v || face[1] == v || face[2] == v) return;
					const core::math::Triangle corners{
						positions[face[0]], positions[face[1]], positions[face[2]]
					};
					const triangles::Nearest nearest = triangles::Closest(x, corners);
					const Vector3 on = triangles::Evaluate(corners, nearest.Weights);
					const float distance = ParticleLength(x - on);
					if (distance >= query) return;
					// Built within the radius of each other and in one piece:
					// the surface's own neighbours, which its links keep
					// apart, not a contact. A whole face is one piece's.
					const Vector3 &rest = rests[v];
					if (onePiece(v, face[0]) &&
						ParticleLength(
							rest -
							triangles::ClosestPoint(rest, {rests[face[0]], rests[face[1]], rests[face[2]]})
						) < radius)
						return;
					state.NearestParticle[v] = std::min(state.NearestParticle[v], distance);
					share.Nearest.push_back({f, distance});
					if (distance >= radius) return;
					OffsetCandidate candidate;
					uint32_t taken[3];
					int count = 0;
					const float w[3] = {nearest.Weights.A, nearest.Weights.B, nearest.Weights.C};
					for (int k = 0; k < 3; ++k)
						if (w[k] > 0.0f) taken[count++] = face[size_t(k)];
					if (nearest.On == triangles::Feature::Face) {
						candidate.Key = FEATURE_FACE | f;
						candidate.Count = 3;
						std::copy(face.begin(), face.end(), candidate.Corners);
					} else if (count == 2) {
						const uint32_t a = std::min(taken[0], taken[1]), b = std::max(taken[0], taken[1]);
						uint32_t edge = UINT32_MAX;
						for (uint32_t e = state.EdgeStart[a]; e < state.EdgeStart[a + 1]; ++e)
							if (edges[state.EdgeItems[e]][1] == b || edges[state.EdgeItems[e]][0] == b)
								edge = state.EdgeItems[e];
						candidate.Key = FEATURE_EDGE | edge;
						candidate.Count = 2;
						candidate.Corners[0] = a;
						candidate.Corners[1] = b;
					} else {
						candidate.Key = FEATURE_CORNER | taken[0];
						candidate.Count = 1;
						candidate.Corners[0] = taken[0];
					}
					bool moves = holds(v);
					for (int k = 0; k < candidate.Count; ++k)
						moves = moves || holds(candidate.Corners[k]);
					if (!moves) return;
					const Vector3 across = (positions[face[1]] - positions[face[0]])
											   .Cross(positions[face[2]] - positions[face[0]]);
					const Vector3 out = x - on;
					if (distance > 1e-7f)
						candidate.Normal = out / distance;
					else
						candidate.Normal =
							across.MagnitudeSquared() > 1e-18f ? across.Unit() : Vector3(0, 1, 0);
					candidates.push_back(candidate);
				});
				if (candidates.empty()) return;
				// One contact per feature, and none with an edge or corner of a face
				// the particle is over: there the face's prism is the contact.
				std::sort(
					candidates.begin(),
					candidates.end(),
					[](const OffsetCandidate &a, const OffsetCandidate &b) { return a.Key < b.Key; }
				);
				candidates.erase(
					std::unique(
						candidates.begin(),
						candidates.end(),
						[](const OffsetCandidate &a, const OffsetCandidate &b) { return a.Key == b.Key; }
					),
					candidates.end()
				);
				auto covered = [&](const OffsetCandidate &c) {
					for (const OffsetCandidate &other : candidates) {
						if (other.Count <= c.Count) continue;
						bool all = true;
						for (int k = 0; k < c.Count; ++k)
							all =
								all && std::find(other.Corners, other.Corners + other.Count, c.Corners[k]) !=
										   other.Corners + other.Count;
						if (all) return true;
					}
					return false;
				};
				for (const OffsetCandidate &candidate : candidates) {
					if (covered(candidate)) continue;
					Touch touch;
					touch.Kind = TouchKind::Feature;
					touch.Count = uint8_t(candidate.Count + 1);
					touch.Particles[0] = v;
					for (int k = 0; k < candidate.Count; ++k)
						touch.Particles[k + 1] = candidate.Corners[k];
					touch.KeyA = v;
					touch.KeyB = candidate.Key;
					touch.Normal = candidate.Normal;
					touch.Offset = radius;
					touch.Friction = friction;
					share.Touches.push_back(touch);
				}
			}
		);

		// Edge against edge, round each edge's centre.
		grid.Cell = query + 2.0f * edgeReach;
		grid.Fill(edgeCentres, edgeBoxes, state.EdgeAlive, query, 0.0f);
		inShares(
			edges.size(),
			state.NearestEdge,
			[&](uint32_t e, Share &share, SeenMarks &seen, std::vector<OffsetCandidate> &) {
				if (!state.EdgeAlive[e]) return;
				const auto &[a0, a1] = edges[e];
				const Vector3 &low = edgeBoxes[e].Low;
				const OffsetBox mine{Vector3(low.X - query, low.Y - query, low.Z - query), edgeBoxes[e].High};
				grid.EachMeeting(mine, edgeCentres[e], query + 2.0f * edgeReach, [&](uint32_t other) {
					if (other <= e || seen.Met(other)) return;
					const auto &[b0, b1] = edges[other];
					if (a0 == b0 || a0 == b1 || a1 == b0 || a1 == b1) return;
					const auto [s, t] = segments::ClosestBetween(
						{positions[a0], positions[a1]}, {positions[b0], positions[b1]}
					);
					const Vector3 offset = ParticleLerp(positions[a0], positions[a1], s) -
										   ParticleLerp(positions[b0], positions[b1], t);
					const float distance = ParticleLength(offset);
					if (distance >= query) return;
					if (onePiece(a0, b0)) {
						const auto [rs, rt] =
							segments::ClosestBetween({rests[a0], rests[a1]}, {rests[b0], rests[b1]});
						if (ParticleLength(
								ParticleLerp(rests[a0], rests[a1], rs) -
								ParticleLerp(rests[b0], rests[b1], rt)
							) < radius)
							return;
					}
					share.Nearest.push_back({e, distance});
					share.Nearest.push_back({other, distance});
					// Where either nearest point is an end, the particle's own
					// contact with the other edge covers it.
					if (distance >= radius || s <= 1e-4f || s >= 1.0f - 1e-4f || t <= 1e-4f ||
						t >= 1.0f - 1e-4f)
						return;
					if (!holds(a0) && !holds(a1) && !holds(b0) && !holds(b1)) return;
					Touch touch;
					touch.Kind = TouchKind::Edges;
					touch.Count = 4;
					touch.Particles[0] = a0;
					touch.Particles[1] = a1;
					touch.Particles[2] = b0;
					touch.Particles[3] = b1;
					touch.KeyA = e;
					touch.KeyB = other;
					const Vector3 across =
						(positions[a1] - positions[a0]).Cross(positions[b1] - positions[b0]);
					touch.Normal = distance > 1e-7f ? offset / distance
													: (across.MagnitudeSquared() > 1e-18f ? across.Unit()
																						  : Vector3(0, 1, 0));
					touch.Offset = radius;
					touch.Friction = friction;
					share.Touches.push_back(touch);
				});
			}
		);

		// Each particle's bound: 0.45 of the nearest gap to a feature not its
		// own, from it, from its edges and from its faces.
		for (uint32_t v = 0; v < n; ++v) {
			if (!holds(v)) continue;
			float nearest = state.NearestParticle[v];
			for (uint32_t k = state.EdgeStart[v]; k < state.EdgeStart[v + 1]; ++k)
				nearest = std::min(nearest, state.NearestEdge[state.EdgeItems[k]]);
			for (uint32_t k = state.FaceStart[v]; k < state.FaceStart[v + 1]; ++k)
				nearest = std::min(nearest, state.NearestFace[state.FaceItems[k]]);
			state.Bounds[v] = std::min(state.Bounds[v], BOUND_SHARE * nearest);
		}
	}
}
