#pragma once

// A mutable bounding-volume hierarchy over a moving proxy set.
//
// `HashGrid` deliberately rebuilds in one count-then-fill pass. DynamicBvh is
// the separate structure for a set whose membership is stable and whose boxes
// usually remain inside a deliberately fat leaf box. Its proxy ids remain
// opaque caller values. In particular, an id is not a persistent identity:
// `Sync` accepts only the same positional proxy sequence and makes a caller
// rebuild when membership or order changes.
//
// @tier L6 · shared

#include <engine/spatial/HashGrid.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::spatial {

	// What the dynamic hierarchy retained after its last synchronisation.
	struct DynamicBvhStats {
		// Number of proxy count.
		size_t ProxyCount = 0;
		// Number of escaped leaves.
		size_t EscapedLeaves = 0;
		// Number of refitted leaves.
		size_t RefittedLeaves = 0;
		// Number of reinserted leaves.
		size_t ReinsertedLeaves = 0;
		// Number of rebuilds.
		size_t Rebuilds = 0;
		// Number of quality rebuilds.
		size_t QualityRebuilds = 0;
		// Number of cached pairs.
		size_t CachedPairs = 0;
		// Cache nodes visited used by this object.
		size_t CacheNodesVisited = 0;
		// Whether pair cache available.
		bool PairCacheAvailable = true;
		// Bytes currently owned by this structure.
		size_t LiveBytes = 0;
		// Bytes retained by this structure for reuse.
		size_t RetainedBytes = 0;
		// Target height in pixels.
		size_t Height = 0;
	};

	// What a sync would change, computed without mutating the hierarchy.
	struct DynamicBvhPreflight {
		// Whether compatible.
		bool Compatible = false;
		// Number of escaped leaves.
		size_t EscapedLeaves = 0;
		// Host-owned pointer for source.
		const Proxy *Source = nullptr;
		// Latest generation observed by this object.
		uint64_t Generation = 0;
	};

	// An incrementally synchronised hierarchy with retained flat storage.
	//
	// Leaves hold tight proxies and fat pruning bounds. Queries always test the
	// tight proxy box before reporting it, so the fat margin changes work only.
	class DynamicBvh {
	  public:
		// The absolute padding placed around each tight leaf bound, in metres.
		static constexpr float FAT_MARGIN = 0.25f;

		// The largest escaped fraction that stays on the incremental path.
		static constexpr size_t MAXIMUM_INCREMENTAL_DENOMINATOR = 8;

		// Replaces the tree with `proxies` in the supplied deterministic order.
		void Rebuild(std::span<const Proxy> proxies);
		// Bounded builds skip the eager pair cache. Pair traversal spends the caller's
		// allowance directly rather than first materialising every fat-leaf pair.
		bool Rebuild(std::span<const Proxy> proxies, TraversalBudget &budget);

		// Reports whether `Sync` can preserve the current topology.
		//
		// The comparison is positional by design. A physics proxy id can be an
		// array index, so treating it as a durable key would retain a leaf for a
		// different collider after a reorder.
		DynamicBvhPreflight Preflight(std::span<const Proxy> proxies) const;

		// Updates tight boxes and refreshes every escaped fat leaf. Small changes
		// refit existing topology; larger changes reinsert leaves. `preflight` must
		// come from this tree for this exact span. The source and generation token
		// reject stale or mismatched plans without another linear scan. Returns
		// false without changing the tree when that contract does not hold.
		bool Sync(std::span<const Proxy> proxies, const DynamicBvhPreflight &preflight);
		// Validates the same exact-span and current-generation preflight before updating.
		// Success disables eager pair caching; escaped leaves use bounded rebuilding.
		// Invalid preflight or refused contained-update fuel leaves the tree unchanged.
		// An escaped rebuild refused fuel returns false and may clear the tree.
		bool
		Sync(std::span<const Proxy> proxies, const DynamicBvhPreflight &preflight, TraversalBudget &budget);

		// Empties the tree while keeping all retained allocations.
		void Clear();

		// Number of live proxy leaves currently indexed by this tree.
		size_t ProxyCount() const {
			return Proxies.size();
		}

		// Returns topology and traversal counters for the current tree.
		DynamicBvhStats Stats() const;

		// Cuts the storage to what the tree holds.
		void ReleaseSpare();

		// Visits every exact unordered leaf pair once. BroadPhase uses this
		// instead of issuing one root query for each moving proxy; its final radix
		// sort remains responsible for public pair order.
		template <class Visit> bool ForEachOverlappingPair(Visit &&visit) const {
			if (PairCacheAvailable) {
				for (uint64_t packed : CandidatePairs) {
					const Proxy &first = Proxies[static_cast<uint32_t>(packed >> 32)];
					const Proxy &second = Proxies[static_cast<uint32_t>(packed)];
					if (first.Bounds.Overlaps(second.Bounds) && !visit(first, second)) {
						return false;
					}
				}
				return true;
			}
			auto exactVisit = [&visit](const Proxy &first, const Proxy &second) {
				return !first.Bounds.Overlaps(second.Bounds) || visit(first, second);
			};
			return Root == INVALID_NODE || ForEachPairNodes(Root, Root, exactVisit);
		}

		// Visits exact overlaps while charging cached candidates or raw node pairs.
		// False means the callback stopped or fuel was refused; prior visits remain
		// partial. Inspect budget.Exhausted to distinguish fuel refusal. Pair order is unspecified.
		template <class Visit> bool ForEachOverlappingPair(Visit &&visit, TraversalBudget &budget) const {
			if (PairCacheAvailable) {
				for (uint64_t packed : CandidatePairs) {
					if (!budget.Consume()) return false;
					const Proxy &first = Proxies[static_cast<uint32_t>(packed >> 32)];
					const Proxy &second = Proxies[static_cast<uint32_t>(packed)];
					if (first.Bounds.Overlaps(second.Bounds) && !visit(first, second)) return false;
				}
				return true;
			}
			auto exactVisit = [&visit](const Proxy &first, const Proxy &second) {
				return !first.Bounds.Overlaps(second.Bounds) || visit(first, second);
			};
			return Root == INVALID_NODE || ForEachPairNodes<true>(Root, Root, exactVisit, &budget);
		}

	  private:
		static constexpr uint32_t INVALID_NODE = UINT32_MAX;
		static constexpr float MAXIMUM_PREDICTED_EXTENSION = 1.0f;
		static constexpr size_t MAXIMUM_CACHED_PAIRS = 1'000'000;

		struct Node {
			core::AABB Bounds;
			uint32_t Parent = INVALID_NODE;
			uint32_t Left = INVALID_NODE;
			uint32_t Right = INVALID_NODE;
			uint32_t ProxyIndex = INVALID_NODE;
		};

		std::vector<Proxy> Proxies;
		std::vector<Node> Nodes;
		std::vector<uint32_t> LeafNodes;
		std::vector<uint32_t> BuildOrder;
		std::vector<uint32_t> BuildKeys;
		std::vector<uint32_t> FreeNodes;
		std::vector<uint64_t> CandidatePairs;
		std::vector<uint64_t> PairScratch;
		std::vector<uint32_t> EscapedProxyIndices;
		std::vector<uint8_t> EscapedProxyFlags;
		uint32_t Root = INVALID_NODE;
		size_t EscapedLeaves = 0;
		size_t RefittedLeaves = 0;
		size_t ReinsertedLeaves = 0;
		size_t RebuildCount = 0;
		size_t QualityRebuildCount = 0;
		size_t CachedHeight = 0;
		size_t CacheNodesVisited = 0;
		bool PairCacheAvailable = true;
		uint64_t SyncGeneration = 0;

		template <bool Bounded = false>
		void RebuildImpl(std::span<const Proxy> proxies, bool cachePairs, TraversalBudget *budget = nullptr);
		bool SyncImpl(std::span<const Proxy> proxies, const DynamicBvhPreflight &preflight, bool cachePairs);
		uint32_t AllocateNode();
		void FreeNode(uint32_t node);
		void InsertLeaf(uint32_t leaf);
		void RemoveLeaf(uint32_t leaf);
		uint32_t BuildBalanced(size_t first, size_t last, uint32_t parent);
		void Refit(uint32_t node);
		bool Contains(const core::AABB &outer, const core::AABB &inner) const;
		core::AABB FatBounds(const core::AABB &bounds) const;
		core::AABB PredictedFatBounds(const core::AABB &previous, const core::AABB &current) const;
		size_t Height(uint32_t node) const;
		void PublishMetrics() const;
		void BuildPairCache();
		void UpdatePairCache();
		void AppendPairsForLeaf(uint32_t proxyIndex);

		template <bool Bounded = false, class Visit>
		bool ForEachPairNodes(
			uint32_t left, uint32_t right, Visit &visit, TraversalBudget *budget = nullptr
		) const {
			if constexpr (Bounded) {
				if (!budget->Consume()) return false;
			}
			const Node &a = Nodes[left];
			const Node &b = Nodes[right];
			if (!a.Bounds.Overlaps(b.Bounds)) {
				return true;
			}
			if (left == right) {
				if (a.ProxyIndex != INVALID_NODE) {
					return true;
				}
				return ForEachPairNodes<Bounded>(a.Left, a.Left, visit, budget) &&
					   ForEachPairNodes<Bounded>(a.Left, a.Right, visit, budget) &&
					   ForEachPairNodes<Bounded>(a.Right, a.Right, visit, budget);
			}
			if (a.ProxyIndex != INVALID_NODE && b.ProxyIndex != INVALID_NODE) {
				const Proxy &first = Proxies[a.ProxyIndex];
				const Proxy &second = Proxies[b.ProxyIndex];
				return visit(first, second);
			}
			if (a.ProxyIndex != INVALID_NODE) {
				return ForEachPairNodes<Bounded>(left, b.Left, visit, budget) &&
					   ForEachPairNodes<Bounded>(left, b.Right, visit, budget);
			}
			if (b.ProxyIndex != INVALID_NODE) {
				return ForEachPairNodes<Bounded>(a.Left, right, visit, budget) &&
					   ForEachPairNodes<Bounded>(a.Right, right, visit, budget);
			}
			const auto surfaceArea = [](const core::AABB &bounds) {
				const core::Vector3 extent = bounds.Size();
				return 2.0f * (extent.X * extent.Y + extent.Y * extent.Z + extent.Z * extent.X);
			};
			const float leftArea = surfaceArea(a.Bounds);
			const float rightArea = surfaceArea(b.Bounds);
			if (leftArea > rightArea || (leftArea == rightArea && left < right)) {
				return ForEachPairNodes<Bounded>(a.Left, right, visit, budget) &&
					   ForEachPairNodes<Bounded>(a.Right, right, visit, budget);
			}
			return ForEachPairNodes<Bounded>(left, b.Left, visit, budget) &&
				   ForEachPairNodes<Bounded>(left, b.Right, visit, budget);
		}

		friend struct TreeInternals;
	};
}
