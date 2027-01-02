#pragma once

// Stable host-side slots for device-resident instance rows.
//
// A draw order is rebuilt per view, but a row only moves when its identity
// leaves the view entirely. The GPU consumes a separate uint index stream, so
// culling and sorting change four bytes per draw without rewriting the packed
// transform and colour behind it.

#include "presentation/InstancePacking.hpp"

#include <engine/core/Name.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace engine::render {

	struct InstanceKey {
		core::Name World;
		uint64_t Source = 0;
		uint64_t Variant = 0;
		uint32_t Fallback = 0;
		// `DrawInstance::Cuts`: what was put elsewhere is another thing, so nothing
		// a view remembers of its slot is taken for where it was.
		uint32_t Cuts = 0;

		bool operator==(const InstanceKey &) const = default;
	};

	struct InstanceKeyHash {
		size_t operator()(const InstanceKey &key) const noexcept;
	};

	struct InstanceUploadRange {
		uint32_t First = 0;
		uint32_t Count = 0;
	};

	// Per-mesh residency and the rows staged in the current renderer frame.
	// The renderer merges one of these from each world for the asset profiler.
	struct AssetInstanceRows {
		core::Name Mesh;
		uint32_t Resident = 0;
		uint32_t Staged = 0;
	};

	class InstanceResidency {
	  public:
		static constexpr size_t PREFIX_WORDS = 8;
		static constexpr size_t PREFIX_RECORD_BYTES = (PREFIX_WORDS + 1) * sizeof(uint32_t);

		void BeginFrame();
		void BeginFrame(uint64_t token);

		uint32_t Upsert(const InstanceKey &key, const GpuInstance &row);
		uint32_t Upsert(
			const InstanceKey &key,
			const GpuInstance &row,
			const scene::DrawInstance &source,
			const MeshEntry &mesh
		);

		// Reuses a packed slot when every input to `ToGpu` matches exactly.
		//
		// @param key    Stable row identity.
		// @param source Current scene row.
		// @param mesh   Current resolved mesh.
		// @param slot   Receives the resident slot whenever the key exists.
		// @return Whether the packed row is already current.
		bool Reuse(
			const InstanceKey &key, const scene::DrawInstance &source, const MeshEntry &mesh, uint32_t &slot
		);

		bool Probe(
			const InstanceKey &key, const scene::DrawInstance &source, const MeshEntry &mesh, uint32_t &slot
		) const;

		// Probes a caller-retained slot without repeating the stable-key hash.
		bool ProbeSlot(
			uint32_t slot, const InstanceKey &key, const scene::DrawInstance &source, const MeshEntry &mesh
		) const;

		// Updates a known slot, falling back to key lookup when its identity changed.
		uint32_t UpsertSlot(
			uint32_t slot,
			const InstanceKey &key,
			const GpuInstance &row,
			const scene::DrawInstance &source,
			const MeshEntry &mesh
		);

		void Touch(uint32_t slot);

		// Whether no row was seen yet in this frame.
		bool SeenNone() const {
			return SeenLive == 0 && !AllSeen;
		}

		// `Touch` for every slot of a view, which may be called after some of them were
		// updated. When the last such call saw all there is, and nothing came or went
		// since, every live row is seen again without walking one.
		//
		// @param slots   The view's slots.
		// @param alone   Whether this view was the first of the frame, so that what was
		//                seen before the call is of these slots. See `SeenNone`.
		// @param covered The caller's memory of the last call. Zero at first, and set
		//                back to zero when `slots` holds another slot than before.
		void TouchAll(std::span<const uint32_t> slots, bool alone, uint64_t &covered);

		// Whether the last `TouchAll` with this memory saw all there is, and nothing came or
		// went since. Asked before a view brings rows of its own, for `TouchAllBut`.
		bool Covers(uint64_t covered) const {
			return covered == Membership;
		}

		// `TouchAll` for a view that covered everything until it changed some rows: all is
		// seen but what it let go of, and only that is looked at when the frame ends.
		//
		// @param left    The slots the view named before and does not any more.
		// @param covered The caller's memory of the last call.
		void TouchAllBut(std::span<const uint32_t> left, uint64_t &covered);

		// One job range's share of a parallel refresh, folded in by `MergeHeld`.
		struct HeldPass {
			std::vector<uint32_t> Dirty;
			uint32_t Seen = 0;
			bool FullRows = false;
		};

		// A parallel refresh rewrites rows whose slots their keys already hold
		// from many threads at once. The caller claims every slot first on one
		// thread, so no two threads write one entry, then touches or refreshes
		// the claimed slots across the pool, each range into its own pass, and
		// merges the passes. A row whose claim fails (its slot is shared or out
		// of range) and a key not yet resident finish serially afterwards.
		//
		// Clears the claims from the previous refresh.
		void BeginClaims();

		// Claims a slot the caller's key holds.
		// @return `false` when the slot is out of range or already claimed.
		bool ClaimHeld(uint32_t slot) {
			if (slot >= Claims.size() || Claims[slot] != 0) return false;
			Claims[slot] = 1;
			return true;
		}

		// `Touch` for a claimed slot.
		void TouchHeld(uint32_t slot, HeldPass &pass);

		// `UpsertSlot` for a claimed slot its key holds.
		void RefreshHeld(
			uint32_t slot,
			const GpuInstance &row,
			const scene::DrawInstance &source,
			const MeshEntry &mesh,
			HeldPass &pass
		);

		// Folds a pass into the frame's seen count and dirty rows, and empties it.
		void MergeHeld(HeldPass &pass);

		// `count` empty passes, reused across frames so a refresh allocates nothing.
		std::span<HeldPass> HeldPasses(size_t count);

		// Whether `slot` is still occupied by `key`. A caller-retained slot can
		// be released by a frame that did not see it, then reused by another key.
		bool Holds(uint32_t slot, const InstanceKey &key) const {
			return slot < Entries.size() && Entries[slot].Occupied && Entries[slot].Key == key;
		}

		// Whether the row of a held slot was packed with this placement.
		bool PlacedAt(uint32_t slot, const core::CFrame &frame) const {
			return Entries[slot].SourceKnown &&
				   std::memcmp(&Entries[slot].Source.Frame, &frame, sizeof(frame)) == 0;
		}

		// What occupies `slot`, or an empty key.
		InstanceKey KeyOf(uint32_t slot) const {
			return slot < Entries.size() && Entries[slot].Occupied ? Entries[slot].Key : InstanceKey{};
		}

		// Changes whenever a slot is released, and differs between instances.
		// Slots a caller recorded under an equal generation are all still held.
		uint64_t Generation() const {
			return CurrentGeneration;
		}

		// The slots that were released since `generation`, or nothing when that is not known.
		std::optional<std::span<const uint32_t>> ReleasedSince(uint64_t generation) const {
			if (generation != FormerGeneration) return std::nullopt;
			return Released;
		}

		void EndFrame();

		void MarkAllDirty();

		void AcknowledgeDirty();

		// Every pending row keeps the acknowledged scale, material and label tail.
		bool PrefixesOnly() const {
			return !Dirty.empty() && !FullRowsDirty;
		}

		std::span<const InstanceUploadRange> DirtyRanges();

		const GpuInstance &Row(uint32_t slot) const;

		// How often the packed row of an occupied slot was written, never zero. While
		// `Generation` is the same, the same number means the same row of the same key.
		uint32_t WritesOf(uint32_t slot) const {
			return slot < Writes.size() ? Writes[slot] : 0;
		}

		std::span<const GpuInstance> PackedRows() const {
			return Packed;
		}

		uint32_t SlotCount() const {
			return static_cast<uint32_t>(Entries.size());
		}

		uint32_t LiveCount() const {
			return Live;
		}

		uint32_t DirtyCount() const {
			return static_cast<uint32_t>(Dirty.size());
		}

		std::vector<AssetInstanceRows> AssetRows() const;

	  private:
		// The contiguous prefix of DrawInstance consumed by ToGpu. The layout
		// assertion in InstanceResidency.cpp keeps the bulk comparison honest.
		struct PackingSource {
			core::CFrame Frame;
			core::Vector3 HalfExtent;
			core::Color3 Tint;
			core::Color3 SurfaceColour;
			core::Color3 EmissiveTint;
			float EmissiveStrength = 0.0f;
		};

		struct Entry {
			InstanceKey Key;
			PackingSource Source;
			float Transparency = 0.0f;
			float AlphaCutoff = 0.5f;
			float Reveal = 0.0f;
			uint32_t FeatureEnable = 0;
			uint32_t FeatureDisable = 0;
			uint32_t ObjectLabel = 0;
			uint32_t SemanticLabel = 0;
			uint32_t PartLabel = 0;
			core::Vector3 MeshCentre;
			core::Vector3 MeshExtent;
			uint64_t Seen = 0;
			scene::AlphaMode Alpha = scene::AlphaMode::Opaque;
			scene::SurfaceResampleMode Resample = scene::SurfaceResampleMode::Default;
			scene::SurfaceEffect Effect = scene::SurfaceEffect::None;
			bool Occupied = false;
			bool Dirty = false;
			bool SourceKnown = false;
			core::Name Mesh;
		};

		uint32_t Upsert(
			const InstanceKey &key,
			const GpuInstance &row,
			const scene::DrawInstance *source,
			const MeshEntry *mesh
		);
		bool
		SourceCurrent(const Entry &entry, const scene::DrawInstance &source, const MeshEntry &mesh) const;
		uint32_t UpdateSlot(
			uint32_t slot, const GpuInstance &row, const scene::DrawInstance *source, const MeshEntry *mesh
		);
		enum class RowChange : uint8_t { Same, Prefix, Full };
		// Stores a held slot's packed row and packing source, saying how much of the row moved.
		RowChange WriteSlot(
			uint32_t slot, const GpuInstance &row, const scene::DrawInstance *source, const MeshEntry *mesh
		);
		// Records the packing inputs `SourceCurrent` compares against.
		static void RecordSource(Entry &entry, const scene::DrawInstance *source, const MeshEntry *mesh);
		void MarkDirty(uint32_t slot);
		// Marks an occupied entry seen in the current frame, counting it once.
		void MarkSeen(Entry &entry);
		void Release(uint32_t slot);
		void ReleaseUnseen();

		std::unordered_map<InstanceKey, uint32_t, InstanceKeyHash> Slots;
		std::vector<Entry> Entries;
		std::vector<GpuInstance> Packed;
		std::vector<uint32_t> Writes;
		std::vector<uint32_t> Free;
		std::vector<uint32_t> Dirty;
		// A bit for each slot, for the order of a long `Dirty`.
		std::vector<uint64_t> DirtyMarks;
		std::vector<InstanceUploadRange> Ranges;
		std::unordered_map<uint32_t, uint32_t> StagedByMesh;
		std::vector<uint8_t> Claims;
		std::vector<HeldPass> Passes;
		uint64_t Frame = 0;
		uint64_t Token = 0;
		uint32_t Live = 0;
		// Occupied entries seen in the current frame. Equal to `Live` means
		// nothing is unseen, so a release needs no scan.
		uint32_t SeenLive = 0;
		// Every live row but those of `Left` counts as seen, whatever its own mark and
		// `SeenLive` say.
		bool AllSeen = false;
		// Slots that go when the frame ends, unless another view marked one as seen.
		std::vector<uint32_t> Left;
		// What the last release took, and the generation before it.
		std::vector<uint32_t> Released;
		uint64_t FormerGeneration = 0;
		// Another number whenever a row came or went. No two tables ever share one.
		uint64_t Membership = NextGeneration();
		bool TokenMode = false;
		bool RangesReady = true;
		bool FullRowsDirty = false;
		uint64_t CurrentGeneration = NextGeneration();

		static uint64_t NextGeneration();
	};
}
