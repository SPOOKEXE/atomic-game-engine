#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/RowFacts.hpp>
#include <engine/scene/RowRanks.hpp>
#include <engine/scene/lod/NearRows.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace engine::scene {

	namespace {
		// Below this a value is arithmetic noise rather than an author's
		// intent. A tween settling on "opaque" lands a few millionths off, and
		// paying a sort and a pipeline switch for that is paying for nothing.
		constexpr float TRANSPARENCY_EPSILON = 1.0f / 1024.0f;

		// **The bit pattern, not the value.** `-0.0f` and `0.0f` compare equal
		// and hash apart, so a sign flip through zero reports a change that is
		// not one. That is the harmless direction: a false difference costs a
		// redraw, a false match shows a stale image, and only one of those is a
		// bug somebody has to find.
		//
		// NaN falls the same way - two NaNs with different payloads hash apart -
		// and for the same reason it does not matter.
		uint32_t BitsOf(float value) {
			uint32_t bits = 0;
			std::memcpy(&bits, &value, sizeof(bits));
			return bits;
		}

		// Two 32-bit fields as one 64-bit word.
		//
		// **`MixSignature` costs the same for one bit as for sixty-four**, so
		// feeding it a 32-bit value wastes half of every mix - and every field
		// on a `DrawInstance` that a surface can see is 32 bits or fewer. Pairing
		// them halves the number of mixes without folding in one bit less.
		//
		// Order within the pair is fixed and arbitrary; what matters is that it
		// is the same on both sides of every comparison, which it is because
		// there is one function.
		constexpr uint64_t Pair(uint32_t high, uint32_t low) {
			return (static_cast<uint64_t>(high) << 32) | static_cast<uint64_t>(low);
		}

		// The seed. FNV's 64-bit offset basis, used as a starting constant
		// rather than as part of FNV - what follows is not FNV, and picking a
		// well-known non-zero start is only so an empty list does not hash to
		// zero and collide with an uninitialised field.
		constexpr uint64_t SIGNATURE_SEED = 0xCBF29CE484222325ull;

		constexpr uint32_t Pack(uint8_t first, uint8_t second, uint8_t third, uint8_t fourth) {
			return uint32_t{first} << 24 | uint32_t{second} << 16 | uint32_t{third} << 8 | fourth;
		}
	}

	bool IsTransparent(const DrawInstance &instance) {
		// Transmission is a surface property rather than coverage, but it still
		// needs the sorted tail: the refractive shader samples the completed opaque
		// image, which cannot include this surface itself.
		return instance.Transparency > TRANSPARENCY_EPSILON ||
			   instance.TransmissionFactor > TRANSPARENCY_EPSILON;
	}

	uint64_t MixSignature(uint64_t hash, uint64_t word) {
		// Boost's `hash_combine` constant and shifts. Chosen because it is the
		// one every reader has already seen: the avalanche matters far less here
		// than for a hash table - a collision costs one skipped redraw of one
		// surface, on one frame - and an unfamiliar mixer would invite somebody
		// to improve it.
		return hash ^ (word + 0x9E3779B97F4A7C15ull + (hash << 6) + (hash >> 2));
	}

	namespace {
		// The four independent accumulators one signature is folded through.
		// **Four chains rather than one, because this is latency-bound and not
		// throughput-bound.** `MixSignature` is a shift, a shift, an add and an
		// xor, and every one of them needs the previous hash - so folding
		// eighteen fields into one accumulator is an eighteen-deep dependency
		// chain per instance that a superscalar core can do nothing with. It
		// measured at 13 ns an instance in `engine.scene.bench.ordering`, which
		// is thirteen times what ordering the whole opaque list costs and made
		// the guard dearer than the redraw it exists to skip: sixteen surfaces
		// over a ten-thousand-instance list is about 2 ms of a frame spent
		// deciding that nothing had changed.
		//
		// Independent lanes let four mixes be in flight at once, and pairing the
		// 32-bit fields halves how many there are. Both are pure rearrangement -
		// every field still lands in the result, still by its bit pattern, and
		// still field-wise rather than over the object representation, which is
		// what `tests/DrawInstance.cpp` pins and what keeps `Reserved` out of it.
		struct SignatureLanes {
			uint64_t A = SIGNATURE_SEED;
			uint64_t B = SIGNATURE_SEED;
			uint64_t C = SIGNATURE_SEED;
			uint64_t D = SIGNATURE_SEED;
		};

		// Folds one instance into the four lanes.
		//
		// Kept in one field-wise fold so padding and reserved bytes never become
		// part of a rendered-surface signature.
		void FoldInstance(SignatureLanes &lanes, const DrawInstance &instance) {
			uint64_t &a = lanes.A;
			uint64_t &b = lanes.B;
			uint64_t &c = lanes.C;
			uint64_t &d = lanes.D;

			const core::CFrame &frame = instance.Frame;

			a = MixSignature(a, Pair(BitsOf(frame.Position.X), BitsOf(frame.Position.Y)));
			b = MixSignature(b, Pair(BitsOf(frame.Position.Z), BitsOf(frame.QuaternionX)));
			c = MixSignature(c, Pair(BitsOf(frame.QuaternionY), BitsOf(frame.QuaternionZ)));
			d = MixSignature(d, Pair(BitsOf(frame.QuaternionW), BitsOf(instance.HalfExtent.X)));

			a = MixSignature(a, Pair(BitsOf(instance.HalfExtent.Y), BitsOf(instance.HalfExtent.Z)));
			b = MixSignature(b, Pair(BitsOf(instance.Tint.R), BitsOf(instance.Tint.G)));
			c = MixSignature(c, Pair(BitsOf(instance.Tint.B), BitsOf(instance.Transparency)));
			// **The mesh alone, where it used to be the mesh and the material.**
			// The material name is gone from a `DrawInstance` - a material is
			// content now and what it resolves to is `Texture`, which is folded
			// in below. Keeping both would have signed one fact twice.
			d = MixSignature(d, Pair(instance.Mesh.Id(), 0u));

			// Preserve every slot bit, including the negative no-surface sentinel.
			// Truncating to a byte aliases distinct captures in the retained image key.
			a = MixSignature(a, Pair(static_cast<uint16_t>(instance.Surface), instance.CastShadow ? 1u : 0u));

			// The three fields v0.9 added. Folded in for the reason every other
			// field is: this signature answers "would drawing this again produce
			// the same image", and a texture swap, a tag change or an alpha mode
			// change all produce a different one.
			b = MixSignature(b, Pair(instance.Texture.Id(), static_cast<uint32_t>(instance.TagMask)));
			d = MixSignature(d, Pair(instance.ObjectLabel, instance.SemanticLabel));
			d = MixSignature(d, Pair(instance.PartLabel, static_cast<uint32_t>(instance.TagMask >> 32u)));
			c = MixSignature(
				c,
				Pair(
					static_cast<uint32_t>(instance.Alpha) | (static_cast<uint32_t>(instance.Resample) << 8u) |
						(static_cast<uint32_t>(instance.Effect) << 16u),
					BitsOf(instance.AlphaCutoff)
				)
			);

			// Material maps and shader selection are visible state too. Omitting one
			// lets a cached mirror keep the old material after streamed content or a
			// live shader arrives, even though the main camera has already changed.
			d = MixSignature(d, Pair(instance.NormalMap.Id(), instance.RoughnessMap.Id()));
			a = MixSignature(a, Pair(instance.OcclusionMap.Id(), instance.HeightMap.Id()));
			b = MixSignature(b, Pair(instance.EmissiveMap.Id(), instance.Shader.Id()));
			c = MixSignature(c, Pair(instance.MetalnessMap.Id(), BitsOf(instance.EmissiveStrength)));
			d = MixSignature(d, Pair(BitsOf(instance.SpecularFactor), BitsOf(instance.TransmissionFactor)));
			d = MixSignature(d, Pair(BitsOf(instance.IndexOfRefraction), BitsOf(instance.Thickness)));
			b = MixSignature(b, Pair(instance.ScatterMap.Id(), BitsOf(instance.Scattering)));
			c = MixSignature(c, Pair(BitsOf(instance.Sparkle), BitsOf(instance.SparkleGrains)));
			d = MixSignature(d, Pair(instance.SkinFirst, instance.SkinCount));
			a = MixSignature(a, Pair(instance.MaterialTexture0.Id(), instance.MaterialTexture1.Id()));
			if (instance.MaterialParameterMask != 0) {
				b = MixSignature(b, instance.MaterialParameterMask);
				for (size_t index = 0; index < 16; index += 2)
					c = MixSignature(
						c,
						Pair(
							BitsOf(instance.MaterialParameters[index]),
							BitsOf(instance.MaterialParameters[index + 1])
						)
					);
			}
			for (size_t level = 0; level < LOD_LEVELS - 1; ++level) {
				a = MixSignature(a, Pair(instance.LodMeshes[level].Id(), BitsOf(instance.LodRatios[level])));
				b = MixSignature(
					b, Pair(BitsOf(instance.LodMinimumDistances[level]), static_cast<uint32_t>(level))
				);
			}
			a = MixSignature(a, Pair(instance.LodBillboard.Id(), 0u));
			c = MixSignature(
				c, Pair(BitsOf(instance.LodTargetQuadArea), static_cast<uint32_t>(instance.LodStrategyMode))
			);
			d = MixSignature(d, Pair(instance.LodLevels, BitsOf(instance.Reveal)));
			c = MixSignature(c, Pair(BitsOf(instance.LodHideDistance), BitsOf(instance.LodImpostorDistance)));
			d = MixSignature(
				d,
				Pair(
					BitsOf(instance.SurfaceColour.R),
					BitsOf(instance.SurfaceColour.G) ^ BitsOf(instance.SurfaceColour.B)
				)
			);
			a = MixSignature(
				a,
				Pair(
					BitsOf(instance.EmissiveTint.R),
					BitsOf(instance.EmissiveTint.G) ^ BitsOf(instance.EmissiveTint.B)
				)
			);
		}

		// The four lanes as one value, in a fixed order.
		//
		// Four mixes for a whole run rather than per instance, so its cost
		// rounds to nothing.
		uint64_t CombineLanes(const SignatureLanes &lanes) {
			return MixSignature(MixSignature(lanes.A, lanes.B), MixSignature(lanes.C, lanes.D));
		}
	}

	uint64_t SignatureOf(std::span<const DrawInstance> instances) {
		// **The value changes between engine versions, and nothing may depend on
		// an old one.** A signature is compared against another produced by this
		// same function within one run; `scene/Registration.cpp` deliberately
		// serialises a `RenderedSignature` as nothing and reads it back as a
		// default, so there is no file and no wire carrying one.
		constexpr size_t SIGNATURE_GRAIN = 4096;
		constexpr size_t SIGNATURE_PARALLEL_MINIMUM = 16'384;
		if (instances.size() < SIGNATURE_PARALLEL_MINIMUM) {
			SignatureLanes lanes;
			for (const DrawInstance &instance : instances) {
				FoldInstance(lanes, instance);
			}
			return CombineLanes(lanes);
		}
		// A long list signs fixed ranges across the pool and folds them in
		// order, so the value depends on the rows alone and not on how many
		// threads ran. At 100,000 rows the serial fold cost 2 to 3 ms a frame.
		const size_t ranges = (instances.size() + SIGNATURE_GRAIN - 1) / SIGNATURE_GRAIN;
		static thread_local std::vector<uint64_t> rangeSignatures;
		rangeSignatures.resize(ranges);
		uint64_t *const out = rangeSignatures.data();
		parallel::Jobs::For(
			ranges,
			1,
			[&](size_t firstRange, size_t endRange) {
				for (size_t range = firstRange; range < endRange; range++) {
					SignatureLanes lanes;
					const size_t end = std::min(instances.size(), (range + 1) * SIGNATURE_GRAIN);
					for (size_t index = range * SIGNATURE_GRAIN; index < end; index++) {
						FoldInstance(lanes, instances[index]);
					}
					out[range] = CombineLanes(lanes);
				}
			},
			2
		);
		uint64_t signature = MixSignature(ranges, instances.size());
		for (size_t range = 0; range < ranges; range++) {
			signature = MixSignature(signature, out[range]);
		}
		return signature;
	}

	namespace {
		// A blended row while it is sorted.
		struct BlendedRow {
			// Lower the farther away.
			uint32_t Nearness;
			uint32_t Index;
		};

		// A number that is lower the greater the distance, and the same for equal ones.
		uint32_t NearnessOf(float distance) {
			constexpr uint32_t SIGN = 0x8000'0000u;
			// Minus zero is as far as zero, and has other bits.
			const uint32_t bits = BitsOf(distance + 0.0f);
			return (bits & SIGN) != 0 ? bits : ~bits & ~SIGN;
		}

		// Puts blended rows farthest first, and rows equally far in source order.
		//
		// By the bytes of the distance, each pass keeping what the last one did: a flight
		// sorts thousands of panes in every frame, and no two frames alike.
		//
		// @param count       How many rows there are. An index past them counts as farthest.
		// @param transparent Row numbers in reverse source order, as both callers fill them.
		// @param placeOf     Where the row of an index is.
		// @param farness     How far away a position counts as.
		template <class PlaceOf, class Farness>
		void SortTransparent(
			size_t count, std::span<uint32_t> transparent, const PlaceOf &placeOf, const Farness &farness
		) {
			constexpr size_t PASSES = 4, VALUES = 256;
			static thread_local std::vector<BlendedRow> rows, moved;
			rows.resize(transparent.size());
			moved.resize(transparent.size());
			std::array<std::array<uint32_t, VALUES>, PASSES> starts{};
			for (size_t place = 0; place < rows.size(); place++) {
				const uint32_t index = transparent[transparent.size() - 1 - place];
				float far = std::numeric_limits<float>::max();
				if (index < count) {
					const float distance = farness(placeOf(index));
					// Not a number is in no order with the others.
					if (!std::isnan(distance)) far = distance;
				}
				const uint32_t nearness = NearnessOf(far);
				rows[place] = {nearness, index};
				for (size_t pass = 0; pass < PASSES; pass++)
					starts[pass][nearness >> (8 * pass) & 0xFF]++;
			}
			for (size_t pass = 0; pass < PASSES; pass++) {
				uint32_t start = 0;
				for (uint32_t &value : starts[pass])
					start += std::exchange(value, start);
				for (const BlendedRow &row : rows)
					moved[starts[pass][row.Nearness >> (8 * pass) & 0xFF]++] = row;
				rows.swap(moved);
			}
			for (size_t place = 0; place < rows.size(); place++)
				transparent[place] = rows[place].Index;
		}

		auto PlaceIn(std::span<const DrawInstance> instances) {
			return [instances](uint32_t index) -> const core::Vector3 & {
				return instances[index].Frame.Position;
			};
		}

		auto DistanceFrom(const core::Vector3 &eye) {
			return [eye](const core::Vector3 &position) { return (position - eye).MagnitudeSquared(); };
		}
	}

	size_t OrderForDrawing(
		std::span<const DrawInstance> instances, const core::Vector3 &eye, std::vector<uint32_t> &order
	) {
		// **Every instance, which is what this always meant.** This is written
		// directly rather than first making an identity list and then asking
		// `OrderSubset` to copy it: the renderer keeps this vector per view, and
		// that second list discarded its reserved storage every frame.
		order.resize(instances.size());

		// The opaque head is filled forward and the transparent tail backward,
		// exactly as `OrderSubset` does. Every index here is valid by construction,
		// unlike a subset supplied by a culling graph.
		size_t opaque = 0;
		size_t transparent = instances.size();
		for (size_t index = 0; index < instances.size(); index++) {
			if (IsTransparent(instances[index])) {
				order[--transparent] = static_cast<uint32_t>(index);
			} else {
				order[opaque++] = static_cast<uint32_t>(index);
			}
		}

		if (opaque == instances.size()) {
			return opaque;
		}

		// Filling the tail backwards reversed it, which `SortTransparent` expects.
		SortTransparent(
			instances.size(),
			std::span<uint32_t>(order).subspan(opaque),
			PlaceIn(instances),
			DistanceFrom(eye)
		);
		return opaque;
	}

	// `OrderSubset` and `OrderAlong`, which differ in what counts as far.
	template <class Farness>
	static size_t OrderBy(
		std::span<const DrawInstance> instances,
		std::span<const uint32_t> from,
		std::vector<uint32_t> &order,
		const RowFacts *facts,
		const Farness &farness
	) {
		// **Resized rather than cleared and filled.** A steady scene calls this
		// every frame per view, and `clear` followed by `push_back` would
		// value-initialise every element only to overwrite it a moment later.
		order.resize(from.size());

		// The opaque head keeps the order the world produced it in, so an opaque
		// scene comes out of this exactly as it went in - which is what makes a
		// recording of one replay, and what makes the cost on a scene with no
		// transparency a single pass and no comparisons.
		size_t opaque = 0;
		size_t transparent = from.size();
		uint32_t *const placed = order.data();

		const bool known = facts != nullptr && facts->Count() == instances.size();
		const uint8_t *const kept = known ? facts->AllFacts().data() : nullptr;
		for (const uint32_t index : from) {
			// **A bad index is dropped rather than dereferenced.** A list is
			// whatever a chain of filter nodes produced, and one of them naming
			// an instance that no longer exists is a mis-wired pipeline - which
			// should be a missing object, not a read off the end.
			if (index >= instances.size()) {
				// Should be unreachable: this always means a filter node handed
				// on an index the draw list no longer holds. Dropped to the
				// transparent tail rather than read, and named rather than
				// swallowed, because it is a pipeline bug and not bad content.
				ENGINE_WARN_EVERY(
					5.0, "draw index {} is past the {} instances the frame holds", index, instances.size()
				);
				order[--transparent] = index;
				continue;
			}

			// Filled from both ends, so both halves are written in one pass without
			// knowing either count in advance. Written to both places, of which one is
			// written again: glass among walls is no pattern a branch could be guessed by.
			const bool through =
				known ? (kept[index] & RowFacts::TRANSPARENT) != 0 : IsTransparent(instances[index]);
			placed[opaque] = index;
			placed[transparent - 1] = index;
			opaque += through ? 0 : 1;
			transparent -= through ? 1 : 0;
		}

		if (opaque == from.size()) {
			return opaque;
		}

		// Rows equally far away keep world order, which is what makes a recording of a
		// scene with coincident transparent faces replay.
		const std::span<uint32_t> blended = std::span<uint32_t>(order).subspan(opaque);
		if (known)
			SortTransparent(
				instances.size(),
				blended,
				[facts](uint32_t index) -> const core::Vector3 & { return facts->PlaceOf(index); },
				farness
			);
		else
			SortTransparent(instances.size(), blended, PlaceIn(instances), farness);

		return opaque;
	}

	size_t OrderSubset(
		std::span<const DrawInstance> instances,
		std::span<const uint32_t> from,
		const core::Vector3 &eye,
		std::vector<uint32_t> &order,
		const RowFacts *facts
	) {
		return OrderBy(instances, from, order, facts, DistanceFrom(eye));
	}

	size_t OrderSubset(
		std::span<const DrawInstance> instances,
		std::span<const uint32_t> from,
		const core::Vector3 &eye,
		std::vector<uint32_t> &order
	) {
		return OrderSubset(instances, from, eye, order, nullptr);
	}

	size_t OrderAlong(
		std::span<const DrawInstance> instances,
		std::span<const uint32_t> from,
		const core::Vector3 &along,
		std::vector<uint32_t> &order,
		const RowFacts *facts
	) {
		return OrderBy(instances, from, order, facts, [along](const core::Vector3 &position) {
			return position.Dot(along);
		});
	}

	size_t OrderAlong(
		std::span<const DrawInstance> instances,
		std::span<const uint32_t> from,
		const core::Vector3 &along,
		std::vector<uint32_t> &order
	) {
		return OrderAlong(instances, from, along, order, nullptr);
	}

	size_t PartitionCasters(
		std::span<const DrawInstance> instances, std::span<uint32_t> order, const RowFacts *facts
	) {
		const bool known = facts != nullptr && facts->Count() == instances.size();
		const auto casts = [instances, known, facts](uint32_t index) {
			return known ? facts->Has(index, RowFacts::CASTS)
						 : index < instances.size() && instances[index].CastShadow;
		};

		// A uniform run is already partitioned. `stable_partition` reserves a
		// temporary even when it cannot move an entry, and all-shadow and
		// no-shadow passes are common enough to make that allocation visible.
		// These short-circuit at the first opposite entry, so a mixed run reaches
		// its stable partition without paying a complete counting pass first.
		if (std::all_of(order.begin(), order.end(), casts)) {
			return order.size();
		}
		if (std::none_of(order.begin(), order.end(), casts)) {
			return 0;
		}

		return static_cast<size_t>(
			std::distance(order.begin(), std::stable_partition(order.begin(), order.end(), casts))
		);
	}

	size_t PartitionCasters(std::span<const DrawInstance> instances, std::span<uint32_t> order) {
		return PartitionCasters(instances, order, nullptr);
	}

	size_t PartitionSurfaces(
		std::span<const DrawInstance> instances, std::span<uint32_t> order, const RowFacts *facts
	) {
		const bool known = facts != nullptr && facts->Count() == instances.size();
		const auto shows = [instances, known, facts](uint32_t index) {
			return known ? facts->Has(index, RowFacts::SURFACE)
						 : index < instances.size() && instances[index].Surface >= 0;
		};
		if (known && !facts->Any(RowFacts::SURFACE)) return 0;

		// **The scan first, because the common scene has no mirror in it.**
		// `stable_partition` allocates a temporary buffer whatever it finds, and
		// with every `Surface` at its default of -1 the partition is a provable
		// no-op - so a mirrorless frame was paying an allocation and two passes
		// to reorder nothing.
		if (std::none_of(order.begin(), order.end(), shows)) {
			return 0;
		}

		const auto boundary = std::stable_partition(order.begin(), order.end(), [&shows](uint32_t index) {
			return !shows(index);
		});
		return static_cast<size_t>(std::distance(boundary, order.end()));
	}

	size_t PartitionSurfaces(std::span<const DrawInstance> instances, std::span<uint32_t> order) {
		return PartitionSurfaces(instances, order, nullptr);
	}

	namespace {
		// Which surface an ordered entry shows, or -1 when it shows none.
		//
		// The bounds test is the same one `PartitionSurfaces` makes and for the
		// same reason: an order may name an index past the end of the list it
		// was built for, and the four copies of that guard which had already
		// drifted are why these predicates live in one file.
		int16_t SurfaceOf(std::span<const DrawInstance> instances, uint32_t index) {
			return index < instances.size() ? instances[index].Surface : int16_t{-1};
		}

		// Groups a run of mirrors by the surface each one shows.
		//
		// **A sort rather than sixteen partitions**, because the run is a
		// handful of panes and a comparison sort over it is cheaper to read than
		// a loop of `stable_partition` calls each allocating its own buffer.
		// Stable, so the order within one surface is whatever the caller
		// established - world order in the opaque head, back-to-front in the
		// blended tail.
		//
		// An index at or above `MAX_SURFACES` sorts to the end and is left out
		// of every run, which is what makes it drop out of the frame rather than
		// index past an array.
		void GroupBySurface(std::span<const DrawInstance> instances, std::span<uint32_t> order) {
			std::stable_sort(order.begin(), order.end(), [instances](uint32_t left, uint32_t right) {
				return SurfaceOf(instances, left) < SurfaceOf(instances, right);
			});
		}

		// Finds where each surface's entries sit in a run that has been grouped.
		//
		// @param instances The draw list the order refers to.
		// @param order     The grouped run.
		// @param base      Where that run starts in the whole order, because the
		//                  runs a pass submits are offsets into the buffer and
		//                  not into this span.
		// @param casters   Whether to partition each group by shadow casting and
		//                  record how many cast. Only the opaque run wants it -
		//                  a blended fragment never reaches the shadow pass.
		// @param out       The plan's per-surface runs, written for the indices
		//                  that appear and left alone for the ones that do not.
		void RecordRuns(
			std::span<const DrawInstance> instances,
			std::span<uint32_t> order,
			uint32_t base,
			bool casters,
			SurfaceRun (&out)[MAX_SURFACES]
		) {
			size_t start = 0;
			while (start < order.size()) {
				const int16_t surface = SurfaceOf(instances, order[start]);
				size_t end = start;
				while (end < order.size() && SurfaceOf(instances, order[end]) == surface) {
					end++;
				}

				// Negative cannot appear - the caller passes only the mirror run
				// - but an index past the cap can, and it is dropped here rather
				// than written past the end of the array.
				if (surface >= 0 && static_cast<uint16_t>(surface) < MAX_SURFACES) {
					SurfaceRun &run = out[surface];
					const auto first = base + static_cast<uint32_t>(start);
					const auto count = static_cast<uint32_t>(end - start);

					if (casters) {
						run.OpaqueFirst = first;
						run.OpaqueCount = count;
						run.OpaqueCasters = static_cast<uint32_t>(
							PartitionCasters(instances, order.subspan(start, end - start))
						);
					} else {
						run.BlendedFirst = first;
						run.BlendedCount = count;
					}
				}

				start = end;
			}
		}
	}

	void GroupSurfaces(
		std::span<const DrawInstance> instances,
		std::span<uint32_t> order,
		uint32_t base,
		bool opaque,
		SurfaceRun (&runs)[MAX_SURFACES]
	) {
		if (order.empty()) {
			return;
		}

		GroupBySurface(instances, order);
		RecordRuns(instances, order, base, opaque, runs);
	}

	namespace {
		// Everything `render` binds per draw, so equal looks can share one. A
		// collision only ends a run early.
		uint64_t StemOf(const DrawInstance &instance) {
			uint64_t look = SIGNATURE_SEED;
			const auto mix = [&look](uint32_t high, uint32_t low) {
				look = MixSignature(look, Pair(high, low));
			};
			mix(instance.Mesh.Id(), instance.Texture.Id());
			mix(instance.NormalMap.Id(), instance.RoughnessMap.Id());
			mix(instance.OcclusionMap.Id(), instance.HeightMap.Id());
			mix(instance.MetalnessMap.Id(), instance.EmissiveMap.Id());
			mix(instance.PackedPbrMap.Id(),
				Pack(
					instance.RoughnessChannel,
					instance.OcclusionChannel,
					instance.HeightChannel,
					instance.MetalnessChannel
				));
			mix(BitsOf(instance.SpecularFactor), BitsOf(instance.TransmissionFactor));
			mix(BitsOf(instance.IndexOfRefraction), BitsOf(instance.Thickness));
			mix(instance.ScatterMap.Id(), BitsOf(instance.Scattering));
			mix(BitsOf(instance.Sparkle), BitsOf(instance.SparkleGrains));
			mix(instance.MaterialTexture0.Id(), instance.MaterialTexture1.Id());
			mix(instance.Shader.Id(), instance.SourceWorld.Id());
			mix(instance.MaterialParameterMask,
				Pack(
					static_cast<uint8_t>(instance.Alpha),
					static_cast<uint8_t>(instance.Resample),
					static_cast<uint8_t>(instance.LodStrategyMode),
					0
				));
			return look;
		}

		uint64_t WithValues(uint64_t look, const DrawInstance &instance) {
			if (instance.MaterialParameterMask == 0) return look;
			for (size_t value = 0; value < std::size(instance.MaterialParameters); value += 2)
				look = MixSignature(
					look,
					Pair(
						BitsOf(instance.MaterialParameters[value]),
						BitsOf(instance.MaterialParameters[value + 1])
					)
				);
			return look;
		}

		uint64_t LookOf(const DrawInstance &instance) {
			return WithValues(StemOf(instance), instance);
		}

		// Whether two rows feed `LookOf` the same fields, compared bit for bit.
		// No hash chain, so a scene of one or two looks learns it has nothing to
		// group without paying `LookOf` for every row.
		bool SameLook(const DrawInstance &left, const DrawInstance &right) {
			const auto name = [](core::Name a, core::Name b) { return a.Id() == b.Id(); };
			const auto bits = [](float a, float b) { return BitsOf(a) == BitsOf(b); };
			if (!name(left.Mesh, right.Mesh) || !name(left.Texture, right.Texture) ||
				!name(left.NormalMap, right.NormalMap) || !name(left.RoughnessMap, right.RoughnessMap) ||
				!name(left.OcclusionMap, right.OcclusionMap) || !name(left.HeightMap, right.HeightMap) ||
				!name(left.MetalnessMap, right.MetalnessMap) || !name(left.EmissiveMap, right.EmissiveMap) ||
				!name(left.PackedPbrMap, right.PackedPbrMap) ||
				left.RoughnessChannel != right.RoughnessChannel ||
				left.OcclusionChannel != right.OcclusionChannel ||
				left.HeightChannel != right.HeightChannel ||
				left.MetalnessChannel != right.MetalnessChannel ||
				!bits(left.SpecularFactor, right.SpecularFactor) ||
				!bits(left.TransmissionFactor, right.TransmissionFactor) ||
				!bits(left.IndexOfRefraction, right.IndexOfRefraction) ||
				!bits(left.Thickness, right.Thickness) || !name(left.ScatterMap, right.ScatterMap) ||
				!bits(left.Scattering, right.Scattering) || !bits(left.Sparkle, right.Sparkle) ||
				!bits(left.SparkleGrains, right.SparkleGrains) ||
				!name(left.MaterialTexture0, right.MaterialTexture0) ||
				!name(left.MaterialTexture1, right.MaterialTexture1) || !name(left.Shader, right.Shader) ||
				!name(left.SourceWorld, right.SourceWorld) ||
				left.MaterialParameterMask != right.MaterialParameterMask || left.Alpha != right.Alpha ||
				left.Resample != right.Resample || left.LodStrategyMode != right.LodStrategyMode)
				return false;
			if (left.MaterialParameterMask == 0) return true;
			for (size_t value = 0; value < std::size(left.MaterialParameters); value++)
				if (!bits(left.MaterialParameters[value], right.MaterialParameters[value])) return false;
			return true;
		}
	}

	uint64_t LookBesideValues(const DrawInstance &row) {
		return StemOf(row);
	}

	void OrderByLabel(std::span<const DrawInstance> instances, std::span<uint32_t> order) {
		const auto label = [instances](uint32_t index) {
			return index < instances.size() ? instances[index].ObjectLabel : 0;
		};
		const auto before = [&label](uint32_t left, uint32_t right) { return label(left) < label(right); };
		if (!std::is_sorted(order.begin(), order.end(), before)) {
			std::stable_sort(order.begin(), order.end(), before);
		}
	}

	void RowFacts::Take(size_t at, const DrawInstance &row) {
		Facts[at] = uint8_t(
			(IsTransparent(row) ? TRANSPARENT : 0) | (row.Surface >= 0 ? SURFACE : 0) |
			(MayEndInImpostor(row) ? IMPOSTOR : 0) | (row.SkinCount != 0 ? SKINNED : 0) |
			(row.CastShadow ? CASTS : 0)
		);
		Places[at] = row.Frame.Position;
		Stems[at] = StemOf(row);
		Hashes[at] = WithValues(Stems[at], row);
	}

	// Adds a row's facts to how many have each, or takes them away with -1.
	void RowFacts::Tally(uint8_t facts, size_t by) {
		for (size_t fact = 0; fact < With.size(); fact++)
			With[fact] += (facts >> fact & 1) != 0 ? by : 0;
	}

	const RowFacts *RowFacts::Read(
		std::span<const DrawInstance> rows,
		uint64_t promise,
		uint64_t from,
		std::span<const uint32_t> written,
		bool moved
	) {
		const bool same = promise != 0 && rows.size() == Rows && promise == Promise && rows.data() == Of;
		// Whoever says what was written since then may have written it into another buffer.
		const bool goesOn = promise != 0 && !same && from != 0 && from == Promise;
		Of = rows.data();
		Rows = rows.size();
		Promise = promise;
		if (!same && !goesOn) {
			Ready = false;
			return nullptr;
		}
		// Rows whose look goes from value to value leave a number behind each time, and are
		// all read again before those are many.
		constexpr size_t LEFT_LOOKS = 4096;
		if (Ready && Numbers.size() > rows.size() + LEFT_LOOKS) Ready = false;
		const auto numberOf = [this](uint64_t look) {
			return Numbers.try_emplace(look, uint32_t(Numbers.size())).first->second;
		};
		constexpr size_t GRAIN = 2048;
		if (std::exchange(Ready, true)) {
			if (same) return this;
			if (Facts.size() != rows.size()) {
				for (size_t at = rows.size(); at < Facts.size(); at++)
					Tally(Facts[at], size_t(-1));
				Facts.resize(rows.size(), 0);
				Places.resize(rows.size());
				RowLooks.resize(rows.size());
				Hashes.resize(rows.size());
				Stems.resize(rows.size());
			}
			if (moved) {
				// The walk below does not ask which of them stood still.
				const auto elsewhere = [&] {
					size_t count = 0;
					for (size_t at = 0; at < rows.size(); at++)
						count += Places[at] != rows[at].Frame.Position ? 1 : 0;
					return count;
				};
				ENGINE_DELTA_ROWS("scene.rows.places", rows.size(), elsewhere());
				parallel::Jobs::For(rows.size(), GRAIN, [&](size_t begin, size_t end) {
					for (size_t at = begin; at < end; at++)
						Places[at] = rows[at].Frame.Position;
				});
			}
			size_t renewed = 0;
			for (const uint32_t at : written) {
				if (at >= rows.size()) continue;
				const uint8_t facts = Facts[at];
				const uint64_t look = Hashes[at];
				const core::Vector3 place = Places[at];
				Tally(facts, size_t(-1));
				Take(at, rows[at]);
				Tally(Facts[at], 1);
				RowLooks[at] = numberOf(Hashes[at]);
				renewed += facts != Facts[at] || look != Hashes[at] || place != Places[at] ? 1 : 0;
			}
			ENGINE_DELTA_ROWS("scene.rows.facts", written.size(), renewed);
			LookCount = uint32_t(Numbers.size());
			return this;
		}
		ENGINE_PROFILE_CAT("scene.row-facts", core::ProfileCategory::Render);
		// arch-waiver delta-name: nothing is known of these rows yet, so every one is new
		ENGINE_DELTA_ROWS("scene.rows.facts", rows.size(), rows.size());
		Facts.resize(rows.size());
		Places.resize(rows.size());
		RowLooks.resize(rows.size());
		Hashes.resize(rows.size());
		Stems.resize(rows.size());
		parallel::Jobs::For(
			rows.size(),
			GRAIN,
			[&](size_t begin, size_t end) {
				for (size_t at = begin; at < end; at++)
					Take(at, rows[at]);
			},
			2
		);
		With = {};
		for (const uint8_t has : Facts)
			Tally(has, 1);
		Numbers.clear();
		for (size_t at = 0; at < rows.size(); at++)
			RowLooks[at] = at > 0 && Hashes[at] == Hashes[at - 1] ? RowLooks[at - 1] : numberOf(Hashes[at]);
		LookCount = uint32_t(Numbers.size());
		return this;
	}

	namespace {
		// Fewer draws than this cost a frame next to nothing.
		constexpr size_t MINIMUM_RUNS = 256;

		// Puts the entries of each group together, keeping their order in it. `Groups` has the
		// number of each entry's group, and `Starts` how many entries each group has.
		void GatherGroups(std::span<uint32_t> order, LookGrouping &storage) {
			uint32_t start = 0;
			for (uint32_t &group : storage.Starts) {
				const uint32_t size = group;
				group = start;
				start += size;
			}
			storage.Grouped.resize(order.size());
			for (size_t at = 0; at < order.size(); at++)
				storage.Grouped[storage.Starts[storage.Groups[at]]++] = order[at];
			std::copy(storage.Grouped.begin(), storage.Grouped.end(), order.begin());
		}

		// Neighbours in an order that look alike: which look, and the first of them.
		struct LookRun {
			uint32_t Look;
			uint32_t First;
		};

		// `GroupByLook` over known looks. Every entry of the order has to be a known row.
		//
		// The looks are counted and moved by runs: a count for each entry waits for the one before
		// it wherever neighbours look alike, as they do where somebody built a wall of one thing.
		bool GroupKnown(std::span<uint32_t> order, LookGrouping &storage, const RowFacts &facts) {
			ENGINE_PROFILE_CAT("group looks.known", core::ProfileCategory::Render);
			static thread_local std::vector<LookRun> runs;
			// How many entries each look has here, and then where its next one goes. All zero
			// between calls, as only the looks that were met are put back: a place has more
			// looks than a view shows.
			static thread_local std::vector<uint32_t> places;
			// The looks as they first appear. With all room made, nothing below can fail and
			// leave counts behind.
			std::vector<uint32_t> &met = storage.Starts;
			if (places.size() < facts.Looks()) places.resize(facts.Looks(), 0);
			met.clear();
			met.reserve(facts.Looks());
			storage.Grouped.resize(order.size());
			runs.resize(order.size() + 1);

			const uint32_t *const looks = facts.AllLooks().data();
			const uint32_t *const rows = order.data();
			LookRun *const run = runs.data();
			size_t count = 0;
			uint32_t previous = std::numeric_limits<uint32_t>::max();
			for (size_t at = 0; at < order.size(); at++) {
				const uint32_t look = looks[rows[at]];
				// Written for every entry and gone on from only where a run starts, as no
				// branch could be guessed.
				run[count] = {look, static_cast<uint32_t>(at)};
				count += look != previous ? 1 : 0;
				previous = look;
			}
			run[count].First = static_cast<uint32_t>(order.size());
			if (count < MINIMUM_RUNS) return false;

			uint32_t *const place = places.data();
			for (size_t at = 0; at < count; at++) {
				uint32_t &entries = place[run[at].Look];
				if (entries == 0) met.push_back(run[at].Look);
				entries += run[at + 1].First - run[at].First;
			}
			const bool worth = met.size() <= count / 2;
			if (worth) {
				uint32_t start = 0;
				for (const uint32_t look : met)
					start += std::exchange(place[look], start);
				uint32_t *const grouped = storage.Grouped.data();
				for (size_t at = 0; at < count; at++) {
					uint32_t to = place[run[at].Look];
					for (uint32_t from = run[at].First; from < run[at + 1].First; from++)
						grouped[to++] = rows[from];
					place[run[at].Look] = to;
				}
				std::copy(storage.Grouped.begin(), storage.Grouped.end(), order.begin());
			}
			for (const uint32_t look : met)
				place[look] = 0;
			return worth;
		}
	}

	bool GroupByLook(
		std::span<const DrawInstance> instances,
		std::span<uint32_t> order,
		LookGrouping &storage,
		const RowFacts *facts
	) {
		constexpr size_t GRAIN = 2048;
		if (order.size() < MINIMUM_RUNS) return false;
		if (facts != nullptr && facts->Count() == instances.size()) {
			// The highest bit of these is set for a row past the last one, which takes no
			// comparison and so goes many at a time.
			const auto last = static_cast<uint32_t>(facts->Count() - 1);
			uint32_t past = 0;
			for (const uint32_t row : order)
				past |= (last - row) | row;
			if ((past >> 31) == 0) return GroupKnown(order, storage, *facts);
		}

		// Each entry first asks whether it continues the previous entry's look,
		// marked in `Groups` before that holds group numbers. Only an entry that
		// starts a run is hashed, and only once there are runs enough to group.
		const auto rowAt = [&](size_t at) -> const DrawInstance * {
			return order[at] < instances.size() ? &instances[order[at]] : nullptr;
		};
		storage.Groups.resize(order.size());
		parallel::Jobs::For(
			order.size(),
			GRAIN,
			[&](size_t begin, size_t end) {
				for (size_t at = begin; at < end; at++) {
					const DrawInstance *row = rowAt(at);
					const DrawInstance *previous = at > 0 ? rowAt(at - 1) : nullptr;
					const bool same =
						at > 0 &&
						(row == nullptr || previous == nullptr ? row == previous : SameLook(*row, *previous));
					storage.Groups[at] = same ? 1u : 0u;
				}
			},
			2
		);
		size_t runs = 1;
		for (size_t at = 1; at < order.size(); at++)
			runs += storage.Groups[at] == 0 ? 1 : 0;
		if (runs < MINIMUM_RUNS) return false;

		storage.Looks.resize(order.size());
		parallel::Jobs::For(
			order.size(),
			GRAIN,
			[&](size_t begin, size_t end) {
				for (size_t at = begin; at < end; at++) {
					if (storage.Groups[at] != 0) continue;
					const DrawInstance *row = rowAt(at);
					storage.Looks[at] = row != nullptr ? LookOf(*row) : 0;
				}
			},
			2
		);
		for (size_t at = 1; at < order.size(); at++)
			if (storage.Groups[at] != 0) storage.Looks[at] = storage.Looks[at - 1];

		ENGINE_PROFILE_CAT("group looks.number", core::ProfileCategory::Render);
		// Number the looks as they first appear, stopping once there are too many
		// for grouping to halve the draws.
		storage.Known.clear();
		storage.Starts.clear();
		storage.Groups.resize(order.size());
		for (size_t at = 0; at < order.size(); at++) {
			if (at > 0 && storage.Looks[at] == storage.Looks[at - 1]) {
				storage.Groups[at] = storage.Groups[at - 1];
			} else {
				const auto next = static_cast<uint32_t>(storage.Starts.size());
				const auto [known, fresh] = storage.Known.try_emplace(storage.Looks[at], next);
				if (fresh) {
					if (storage.Starts.size() >= runs / 2) return false;
					storage.Starts.push_back(0);
				}
				storage.Groups[at] = known->second;
			}
			storage.Starts[storage.Groups[at]]++;
		}

		GatherGroups(order, storage);
		return true;
	}

	bool
	GroupByLook(std::span<const DrawInstance> instances, std::span<uint32_t> order, LookGrouping &storage) {
		return GroupByLook(instances, order, storage, nullptr);
	}

	ScenePlan OrderScene(
		std::span<const DrawInstance> instances,
		const core::Vector3 &eye,
		std::vector<uint32_t> &order,
		LookGrouping *grouping,
		const RowRanks *ranks,
		const RowFacts *facts
	) {
		ScenePlan plan;

		const size_t opaque = ranks != nullptr && ranks->Count() == instances.size()
								  ? OrderSubset(instances, ranks->Rows(), eye, order, facts)
								  : OrderForDrawing(instances, eye, order);
		plan.Opaque = static_cast<uint32_t>(opaque);
		plan.Transparent = static_cast<uint32_t>(instances.size() - opaque);

		// **Mirrors to the back of the blended tail, keeping their sort.** See
		// `ScenePlan::TransparentSurfaces` for why they go last and what that
		// costs.
		if (plan.Transparent > 0) {
			plan.TransparentSurfaces = static_cast<uint32_t>(PartitionSurfaces(
				instances, std::span<uint32_t>(order.data() + opaque, plan.Transparent), facts
			));

			// **Grouped by index, which costs the blended tail part of its
			// depth order and is worth it.** Two mirrors at different depths are
			// drawn in index order rather than far-to-near, so a nearer pane may
			// be blended before a farther one. That was already true across the
			// mirror/non-mirror boundary - `TransparentSurfaces` documents the
			// trade - and this extends it between mirrors, because a texture
			// per surface means a sampler binding per surface and an order that
			// interleaved them would need one draw call per pane.
			//
			// Within one surface the far-to-near sort survives, because the sort
			// is stable.
			if (plan.TransparentSurfaces > 0) {
				const std::span<uint32_t> mirrors(
					order.data() + opaque + (plan.Transparent - plan.TransparentSurfaces),
					plan.TransparentSurfaces
				);
				GroupSurfaces(
					instances,
					mirrors,
					static_cast<uint32_t>(opaque) + (plan.Transparent - plan.TransparentSurfaces),
					false,
					plan.Runs
				);
			}
		}

		if (opaque == 0) {
			return plan;
		}

		// **Mirrors to the back of the opaque head, so the surface pass can
		// skip them.** A mirror sits between its own reflection camera and the
		// world - the camera is *behind* the plane looking through it - so
		// drawing the pane into its own reflection fills the texture with the
		// pane, and the mirror then shows itself. That reads as a mirror which
		// is not working at all rather than as an ordering mistake.
		//
		// Physically right as well as necessary: nothing sees itself in its own
		// reflection.
		const std::span<uint32_t> head(order.data(), opaque);
		plan.Surfaces = static_cast<uint32_t>(PartitionSurfaces(instances, head, facts));
		plan.Reflected = plan.Opaque - plan.Surfaces;

		// Casters within the non-mirror run. Nested rather than replacing the
		// partition above, for the reason `ScenePlan::SurfaceCasters` gives.
		plan.ReflectedCasters =
			static_cast<uint32_t>(PartitionCasters(instances, head.subspan(0, plan.Reflected), facts));
		if (grouping != nullptr) {
			GroupByLook(instances, head.subspan(0, plan.ReflectedCasters), *grouping, facts);
			GroupByLook(
				instances,
				head.subspan(plan.ReflectedCasters, plan.Reflected - plan.ReflectedCasters),
				*grouping,
				facts
			);
		}

		// **The mirrors are grouped by surface and then split by caster inside
		// each group**, which is the order the two demands can both be met in.
		// The surface pass has to bind one texture per index, so grouping comes
		// first; the shadow pass only needs its casters contiguous *somewhere*
		// it can be told about, and `SurfaceRun::OpaqueCasters` tells it.
		if (plan.Surfaces > 0) {
			const std::span<uint32_t> mirrors = head.subspan(plan.Reflected, plan.Surfaces);
			GroupSurfaces(instances, mirrors, plan.Reflected, true, plan.Runs);

			for (const SurfaceRun &run : plan.Runs) {
				plan.SurfaceCasters += run.OpaqueCasters;
			}
		}

		return plan;
	}

	namespace {
		// The runs of an order that hold plain things, and behind them those with no row.
		enum SceneRun : size_t { CASTERS, SHADELESS, SURFACES, BLENDED, NOWHERE, SCENE_RUNS };

		SceneRun RunOf(const DrawInstance &row) {
			if (row.Surface >= 0) return SURFACES;
			if (IsTransparent(row)) return BLENDED;
			return row.CastShadow ? CASTERS : SHADELESS;
		}

		// An order cut into its runs, of which entries go from one to another.
		struct RunsOfOrder {
			ScenePlan &Plan;
			std::vector<uint32_t> &Order;
			std::vector<uint32_t> &Places;
			// Behind the last entry of each run.
			std::array<uint32_t, SCENE_RUNS> Ends;
			// How far the surfaces went.
			int32_t Shifted = 0;

			SceneRun At(uint32_t place) const {
				size_t run = CASTERS;
				while (place >= Ends[run])
					run++;
				return static_cast<SceneRun>(run);
			}

			void Put(uint32_t row, uint32_t place) {
				Order[place] = row;
				Places[row] = place;
			}

			// Moves all surfaces by one place, as each of their ranges is one thing. The free place
			// is before the first of them, or behind the last.
			void Shift(bool back) {
				const uint32_t first = Ends[SHADELESS], end = Ends[SURFACES];
				if (back)
					for (uint32_t place = first + 1; place < end; place++)
						Put(Order[place], place - 1);
				else
					for (uint32_t place = end - 1; place > first; place--)
						Put(Order[place - 1], place);
				Shifted += back ? -1 : 1;
			}

			// Takes a row to another run. Each run on the way gives the place at its one end for
			// the one at its other.
			void Take(uint32_t row, SceneRun to) {
				uint32_t hole = Places[row];
				size_t run = At(hole);
				for (; run < to; run++) {
					const uint32_t last = Ends[run] - 1;
					if (run == SURFACES) {
						Shift(true);
					} else if (hole != last)
						Put(Order[last], hole);
					hole = last;
					Ends[run]--;
				}
				for (; run > to; run--) {
					const uint32_t first = Ends[run - 1];
					if (run == SURFACES) {
						Shift(false);
					} else if (hole != first)
						Put(Order[first], hole);
					hole = first;
					Ends[run - 1]++;
				}
				Put(row, hole);
			}
		};
	}

	bool KeepSceneOrder(
		std::span<const DrawInstance> instances,
		std::span<const uint32_t> written,
		ScenePlan &plan,
		std::vector<uint32_t> &order,
		std::vector<uint32_t> &places
	) {
		const auto had = static_cast<uint32_t>(order.size()), has = static_cast<uint32_t>(instances.size());
		if (plan.TransparentSurfaces != 0 || places.size() != had || plan.Opaque + plan.Transparent != had)
			return false;
		RunsOfOrder runs{plan, order, places, {plan.ReflectedCasters, plan.Reflected, plan.Opaque, had, had}};
		const auto stands = [&](uint32_t row) { return places[row] < had && order[places[row]] == row; };
		size_t fresh = 0;
		for (const uint32_t row : written) {
			if (row >= has) return false;
			const SceneRun to = RunOf(instances[row]);
			if (row >= had) {
				if (to == SURFACES) return false;
				fresh++;
				continue;
			}
			if (!stands(row)) return false;
			if (to != SURFACES && runs.At(places[row]) != SURFACES) continue;
			// A surface may be written where it stands in the range it belongs to.
			if (to != runs.At(places[row]) || instances[row].Surface >= int32_t(MAX_SURFACES)) return false;
			const SurfaceRun &own = plan.Runs[instances[row].Surface];
			const uint32_t in = places[row] - own.OpaqueFirst;
			if (IsTransparent(instances[row]) || places[row] < own.OpaqueFirst || in >= own.OpaqueCount ||
				(in < own.OpaqueCasters) != instances[row].CastShadow)
				return false;
		}
		if (has > had && fresh != has - had) return false;
		for (uint32_t row = has; row < had; row++)
			if (!stands(row) || runs.At(places[row]) == SURFACES) return false;

		// New rows come from behind the last run, and the ones that are gone end there.
		if (has > had) {
			order.resize(has);
			places.resize(has);
			for (uint32_t row = had; row < has; row++)
				runs.Put(row, row);
			runs.Ends[NOWHERE] = has;
		}
		for (const uint32_t row : written)
			if (const SceneRun to = RunOf(instances[row]); to != SURFACES) runs.Take(row, to);
		for (uint32_t row = has; row < had; row++)
			runs.Take(row, NOWHERE);
		order.resize(has);
		places.resize(has);
		if (runs.Shifted != 0)
			for (SurfaceRun &run : plan.Runs)
				if (run.OpaqueCount != 0) run.OpaqueFirst += static_cast<uint32_t>(runs.Shifted);
		plan.ReflectedCasters = runs.Ends[CASTERS];
		plan.Reflected = runs.Ends[SHADELESS];
		plan.Opaque = runs.Ends[SURFACES];
		plan.Transparent = runs.Ends[BLENDED] - runs.Ends[SURFACES];
		return true;
	}

	bool AnyLodHider(std::span<const DrawInstance> instances) {
		return std::any_of(instances.begin(), instances.end(), [](const DrawInstance &instance) {
			return instance.LodHideDistance > 0.0f;
		});
	}

	bool PastHideDistance(const DrawInstance &instance, const core::Vector3 &eye, float scale) {
		if (!(instance.LodHideDistance > 0.0f)) return false;
		return (instance.Frame.Position - eye).Magnitude() * scale >= instance.LodHideDistance;
	}

	void HideByDistance(
		std::span<const DrawInstance> instances,
		const core::Vector3 &eye,
		std::vector<DrawInstance> &out,
		std::span<const uint32_t> marked,
		std::vector<uint32_t> *retained,
		float scale
	) {
		out.clear();
		out.reserve(instances.size());
		if (retained) {
			retained->clear();
			retained->reserve(marked.size());
		}
		size_t nextMark = 0;
		for (size_t index = 0; index < instances.size(); ++index) {
			const DrawInstance &instance = instances[index];
			if (PastHideDistance(instance, eye, scale)) continue;
			if (retained) {
				while (nextMark < marked.size() && marked[nextMark] < index)
					++nextMark;
				if (nextMark < marked.size() && marked[nextMark] == index)
					retained->push_back(static_cast<uint32_t>(out.size()));
			}
			out.push_back(instance);
		}
	}

	uint64_t NearRows::PromiseOf(uint64_t promise) const {
		// No other list has the promise of the whole one, as another number is mixed in.
		return promise == 0 ? 0 : NonzeroSignature(MixSignature(MixSignature(promise, 0x4E656172), Choice));
	}

	void NearRows::TakeOut(uint32_t row) {
		const uint32_t place = std::exchange(Places[row], NOWHERE);
		if (place + 1 != Kept.size()) {
			Kept[place] = Kept.back();
			KeptRows[place] = KeptRows.back();
			Places[KeptRows[place]] = place;
			Renewed.push_back(place);
		}
		Kept.pop_back();
		KeptRows.pop_back();
		Crossed = true;
	}

	void NearRows::Append(const DrawInstance &instance, uint32_t row) {
		Places[row] = static_cast<uint32_t>(Kept.size());
		Renewed.push_back(Places[row]);
		Kept.push_back(instance);
		KeptRows.push_back(row);
		Crossed = true;
	}

	void NearRows::Follow(
		std::span<const DrawInstance> rows,
		const core::Vector3 &eye,
		float scale,
		std::span<const uint32_t> written
	) {
		const auto has = static_cast<uint32_t>(rows.size());
		for (uint32_t row = has; row < Places.size(); row++)
			if (Places[row] != NOWHERE) TakeOut(row);
		while (!Hiders.empty() && Hiders.back().Row >= has)
			Hiders.pop_back();
		Places.resize(has, NOWHERE);
		for (const uint32_t row : written) {
			if (row >= has) continue;
			const DrawInstance &instance = rows[row];
			const auto hider = std::ranges::lower_bound(Hiders, row, {}, &Hider::Row);
			const bool known = hider != Hiders.end() && hider->Row == row;
			const Hider now{instance.Frame.Position, instance.LodHideDistance, row};
			if (!(instance.LodHideDistance > 0.0f)) {
				if (known) Hiders.erase(hider);
				if (Places[row] == NOWHERE) {
					Append(instance, row);
					continue;
				}
			} else if (known)
				*hider = now;
			else
				Hiders.insert(hider, now);
			if (Places[row] == NOWHERE) continue;
			Kept[Places[row]] = instance;
			Renewed.push_back(Places[row]);
		}
		for (const Hider &hider : Hiders) {
			const bool hidden = (hider.Place - eye).Magnitude() * scale >= hider.Distance;
			if (hidden == (Places[hider.Row] == NOWHERE)) continue;
			if (hidden)
				TakeOut(hider.Row);
			else
				Append(rows[hider.Row], hider.Row);
		}
	}

	uint64_t NearRows::Read(
		std::span<const DrawInstance> rows,
		uint64_t promise,
		const core::Vector3 &eye,
		float scale,
		uint64_t from,
		std::span<const uint32_t> written
	) {
		const bool same = promise != 0 && promise == Promise && rows.size() == Places.size();
		const bool told = !same && promise != 0 && from != 0 && from == Promise;
		Before = 0;
		Renewed.clear();
		Crossed = false;
		Held = Kept.size();
		if (same || told) {
			const uint64_t before = PromiseOf(Promise);
			Follow(rows, eye, scale, same ? std::span<const uint32_t>{} : written);
			ENGINE_DELTA_ROWS("scene.rows.near", Hiders.size(), Renewed.size());
			// One promise of the whole list goes with many choices, as the eye moves.
			if (Crossed) Choice++;
			Promise = promise;
			if (told || Crossed) Before = before;
			return PromiseOf(promise);
		}
		HideByDistance(rows, eye, Kept, {}, nullptr, scale);
		Hiders.clear();
		KeptRows.clear();
		Places.assign(rows.size(), NOWHERE);
		for (uint32_t row = 0; row < rows.size(); row++) {
			const DrawInstance &instance = rows[row];
			if (instance.LodHideDistance > 0.0f)
				Hiders.push_back({instance.Frame.Position, instance.LodHideDistance, row});
			if (PastHideDistance(instance, eye, scale)) continue;
			Places[row] = static_cast<uint32_t>(KeptRows.size());
			KeptRows.push_back(row);
		}
		ENGINE_DELTA_ROWS("scene.rows.near", rows.size(), Kept.size());
		Promise = promise;
		Choice++;
		return PromiseOf(promise);
	}

	void NearRows::Carry(std::span<const uint32_t> marked, std::vector<uint32_t> &retained) const {
		retained.clear();
		for (const uint32_t row : marked)
			if (row < Places.size() && Places[row] != NOWHERE) retained.push_back(Places[row]);
		std::sort(retained.begin(), retained.end());
	}

	void NearRows::Clear() {
		// The number of the choice goes on, so that no old promise is given again.
		const uint64_t choice = Choice;
		*this = {};
		Choice = choice;
	}
}
