#include "resources/InstanceResidency.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstring>
#include <limits>
#include <type_traits>
#include <utility>

namespace engine::render {
	static_assert(std::is_standard_layout_v<scene::DrawInstance>);
	static_assert(offsetof(GpuInstance, Scale) == InstanceResidency::PREFIX_WORDS * sizeof(uint32_t));

	size_t InstanceKeyHash::operator()(const InstanceKey &key) const noexcept {
		size_t hash = std::hash<core::Name>{}(key.World);
		const auto mix = [&hash](uint64_t value) {
			hash ^= std::hash<uint64_t>{}(value) + 0x9E3779B97F4A7C15ull + (hash << 6) + (hash >> 2);
		};
		mix(key.Source);
		mix(key.Variant);
		mix(key.Fallback);
		mix(key.Cuts);
		return hash;
	}

	uint64_t InstanceResidency::NextGeneration() {
		static std::atomic<uint64_t> next{1};
		return next.fetch_add(1, std::memory_order_relaxed);
	}

	void InstanceResidency::BeginFrame() {
		TokenMode = false;
		StagedByMesh.clear();
		Frame++;
		SeenLive = 0;
		AllSeen = false;
		if (Frame == 0) {
			for (Entry &entry : Entries) {
				entry.Seen = 0;
			}
			Frame = 1;
		}
		Dirty.clear();
		Ranges.clear();
		RangesReady = true;
		FullRowsDirty = false;
		for (Entry &entry : Entries) {
			entry.Dirty = false;
		}
	}

	void InstanceResidency::BeginFrame(uint64_t token) {
		if (TokenMode && Token == token) {
			return;
		}
		if (TokenMode && Frame > 0) {
			ReleaseUnseen();
		}
		TokenMode = true;
		Token = token;
		StagedByMesh.clear();
		Frame++;
		SeenLive = 0;
		AllSeen = false;
		if (Frame == 0) {
			for (Entry &entry : Entries) {
				entry.Seen = 0;
			}
			Frame = 1;
		}
	}

	uint32_t InstanceResidency::Upsert(const InstanceKey &key, const GpuInstance &row) {
		return Upsert(key, row, nullptr, nullptr);
	}

	uint32_t InstanceResidency::Upsert(
		const InstanceKey &key,
		const GpuInstance &row,
		const scene::DrawInstance &source,
		const MeshEntry &mesh
	) {
		return Upsert(key, row, &source, &mesh);
	}

	bool InstanceResidency::Reuse(
		const InstanceKey &key, const scene::DrawInstance &source, const MeshEntry &mesh, uint32_t &slot
	) {
		const bool current = Probe(key, source, mesh, slot);
		if (slot < Entries.size()) {
			Touch(slot);
		}
		return current;
	}

	bool InstanceResidency::Probe(
		const InstanceKey &key, const scene::DrawInstance &source, const MeshEntry &mesh, uint32_t &slot
	) const {
		static_assert(offsetof(scene::DrawInstance, Mesh) == sizeof(PackingSource));
		static_assert(
			offsetof(scene::DrawInstance, AlphaCutoff) ==
			offsetof(scene::DrawInstance, Transparency) + sizeof(float)
		);
		static_assert(offsetof(Entry, AlphaCutoff) == offsetof(Entry, Transparency) + sizeof(float));
		slot = std::numeric_limits<uint32_t>::max();
		const auto found = Slots.find(key);
		if (found == Slots.end()) {
			return false;
		}

		slot = found->second;
		return ProbeSlot(slot, key, source, mesh);
	}

	bool InstanceResidency::ProbeSlot(
		uint32_t slot, const InstanceKey &key, const scene::DrawInstance &source, const MeshEntry &mesh
	) const {
		return slot < Entries.size() && Entries[slot].Occupied && Entries[slot].Key == key &&
			   SourceCurrent(Entries[slot], source, mesh);
	}

	bool InstanceResidency::SourceCurrent(
		const Entry &entry, const scene::DrawInstance &source, const MeshEntry &mesh
	) const {
		return entry.SourceKnown && std::memcmp(&entry.Source, &source, sizeof(entry.Source)) == 0 &&
			   std::memcmp(&entry.Transparency, &source.Transparency, sizeof(float) * 2) == 0 &&
			   entry.FeatureEnable == (source.RenderFeatures.Enable & scene::ALL_RENDER_FEATURES) &&
			   entry.FeatureDisable == (source.RenderFeatures.Disable & scene::ALL_RENDER_FEATURES) &&
			   entry.ObjectLabel == source.ObjectLabel && entry.SemanticLabel == source.SemanticLabel &&
			   entry.PartLabel == source.PartLabel && entry.Alpha == source.Alpha &&
			   entry.Resample == source.Resample && entry.Effect == source.Effect &&
			   entry.Reveal == source.Reveal &&
			   std::memcmp(&entry.MeshCentre, &mesh.Centre, sizeof(core::Vector3)) == 0 &&
			   std::memcmp(&entry.MeshExtent, &mesh.Extent, sizeof(core::Vector3)) == 0;
	}

	void InstanceResidency::MarkSeen(Entry &entry) {
		if (entry.Seen == Frame) return;
		entry.Seen = Frame;
		SeenLive++;
	}

	void InstanceResidency::Touch(uint32_t slot) {
		MarkSeen(Entries[slot]);
	}

	void InstanceResidency::TouchAll(std::span<const uint32_t> slots, bool alone, uint64_t &covered) {
		if (covered == Membership) {
			AllSeen = true;
			return;
		}
		for (const uint32_t slot : slots)
			MarkSeen(Entries[slot]);
		covered = alone && !AllSeen && SeenLive == Live ? Membership : 0;
	}

	void InstanceResidency::TouchAllBut(std::span<const uint32_t> left, uint64_t &covered) {
		if (left.empty()) {
			AllSeen = true;
			covered = Membership;
			return;
		}
		// Another view saw every row, those of `left` as well.
		if (std::exchange(AllSeen, true)) {
			covered = 0;
			return;
		}
		Left.assign(left.begin(), left.end());
		// Who else covered everything until now also named what goes.
		covered = Membership = NextGeneration();
	}

	uint32_t InstanceResidency::Upsert(
		const InstanceKey &key,
		const GpuInstance &row,
		const scene::DrawInstance *source,
		const MeshEntry *mesh
	) {
		const auto found = Slots.find(key);
		if (found != Slots.end()) {
			return UpdateSlot(found->second, row, source, mesh);
		}

		uint32_t slot = std::numeric_limits<uint32_t>::max();
		while (!Free.empty()) {
			const uint32_t candidate = Free.back();
			Free.pop_back();
			if (candidate < Entries.size() && !Entries[candidate].Occupied) {
				slot = candidate;
				break;
			}
		}
		if (slot == std::numeric_limits<uint32_t>::max()) {
			slot = static_cast<uint32_t>(Entries.size());
			Entries.emplace_back();
			Packed.emplace_back();
			Writes.emplace_back();
		}

		Entry &entry = Entries[slot];
		entry.Key = key;
		Packed[slot] = row;
		Writes[slot] = std::max(Writes[slot] + 1, 1u);
		entry.Occupied = true;
		MarkSeen(entry);
		RecordSource(entry, source, mesh);
		Slots.emplace(key, slot);
		Live++;
		Membership = NextGeneration();
		FullRowsDirty = true;
		MarkDirty(slot);
		return slot;
	}

	uint32_t InstanceResidency::UpsertSlot(
		uint32_t slot,
		const InstanceKey &key,
		const GpuInstance &row,
		const scene::DrawInstance &source,
		const MeshEntry &mesh
	) {
		if (slot < Entries.size() && Entries[slot].Occupied && Entries[slot].Key == key) {
			return UpdateSlot(slot, row, &source, &mesh);
		}
		return Upsert(key, row, &source, &mesh);
	}

	uint32_t InstanceResidency::UpdateSlot(
		uint32_t slot, const GpuInstance &row, const scene::DrawInstance *source, const MeshEntry *mesh
	) {
		MarkSeen(Entries[slot]);
		const RowChange change = WriteSlot(slot, row, source, mesh);
		if (change != RowChange::Same) {
			// A later prefix edit cannot erase a tail edit still awaiting submission.
			FullRowsDirty = FullRowsDirty || change == RowChange::Full;
			MarkDirty(slot);
		}
		return slot;
	}

	InstanceResidency::RowChange InstanceResidency::WriteSlot(
		uint32_t slot, const GpuInstance &row, const scene::DrawInstance *source, const MeshEntry *mesh
	) {
		RowChange change = RowChange::Same;
		if (std::memcmp(&Packed[slot], &row, sizeof(row)) != 0) {
			constexpr size_t prefixBytes = PREFIX_WORDS * sizeof(uint32_t);
			const auto *previous = reinterpret_cast<const std::byte *>(&Packed[slot]);
			const auto *current = reinterpret_cast<const std::byte *>(&row);
			change =
				std::memcmp(previous + prefixBytes, current + prefixBytes, sizeof(row) - prefixBytes) != 0
					? RowChange::Full
					: RowChange::Prefix;
			Packed[slot] = row;
			Writes[slot] = std::max(Writes[slot] + 1, 1u);
		}
		RecordSource(Entries[slot], source, mesh);
		return change;
	}

	void
	InstanceResidency::RecordSource(Entry &entry, const scene::DrawInstance *source, const MeshEntry *mesh) {
		entry.SourceKnown = source != nullptr && mesh != nullptr;
		entry.Mesh = entry.SourceKnown ? source->Mesh : core::Name{};
		if (entry.SourceKnown) {
			entry.Source = PackingSource{
				source->Frame,
				source->HalfExtent,
				source->Tint,
				source->SurfaceColour,
				source->EmissiveTint,
				source->EmissiveStrength,
			};
			entry.Transparency = source->Transparency;
			entry.AlphaCutoff = source->AlphaCutoff;
			entry.FeatureEnable = source->RenderFeatures.Enable & scene::ALL_RENDER_FEATURES;
			entry.FeatureDisable = source->RenderFeatures.Disable & scene::ALL_RENDER_FEATURES;
			entry.ObjectLabel = source->ObjectLabel;
			entry.SemanticLabel = source->SemanticLabel;
			entry.PartLabel = source->PartLabel;
			entry.Alpha = source->Alpha;
			entry.Resample = source->Resample;
			entry.Effect = source->Effect;
			entry.Reveal = source->Reveal;
			entry.MeshCentre = mesh->Centre;
			entry.MeshExtent = mesh->Extent;
		}
	}

	void InstanceResidency::BeginClaims() {
		Claims.assign(Entries.size(), 0);
	}

	void InstanceResidency::TouchHeld(uint32_t slot, HeldPass &pass) {
		Entry &entry = Entries[slot];
		if (entry.Seen == Frame) return;
		entry.Seen = Frame;
		pass.Seen++;
	}

	void InstanceResidency::RefreshHeld(
		uint32_t slot,
		const GpuInstance &row,
		const scene::DrawInstance &source,
		const MeshEntry &mesh,
		HeldPass &pass
	) {
		TouchHeld(slot, pass);
		const RowChange change = WriteSlot(slot, row, &source, &mesh);
		if (change == RowChange::Same) return;
		pass.FullRows = pass.FullRows || change == RowChange::Full;
		Entry &entry = Entries[slot];
		if (!entry.Dirty) {
			entry.Dirty = true;
			pass.Dirty.push_back(slot);
		}
	}

	void InstanceResidency::MergeHeld(HeldPass &pass) {
		SeenLive += pass.Seen;
		if (!pass.Dirty.empty()) {
			Dirty.insert(Dirty.end(), pass.Dirty.begin(), pass.Dirty.end());
			RangesReady = false;
		}
		FullRowsDirty = FullRowsDirty || pass.FullRows;
		pass.Dirty.clear();
		pass.Seen = 0;
		pass.FullRows = false;
	}

	std::span<InstanceResidency::HeldPass> InstanceResidency::HeldPasses(size_t count) {
		if (Passes.size() < count) Passes.resize(count);
		for (size_t index = 0; index < count; index++) {
			Passes[index].Dirty.clear();
			Passes[index].Seen = 0;
			Passes[index].FullRows = false;
		}
		return std::span(Passes).first(count);
	}

	void InstanceResidency::EndFrame() {
		if (TokenMode) {
			return;
		}
		ReleaseUnseen();
	}

	void InstanceResidency::Release(uint32_t slot) {
		Entry &entry = Entries[slot];
		Slots.erase(entry.Key);
		entry.Occupied = false;
		entry.Dirty = false;
		Free.push_back(slot);
		Live--;
		Released.push_back(slot);
	}

	void InstanceResidency::ReleaseUnseen() {
		// Every live entry was seen this frame, so there is nothing to release
		// and the tail and dirty list are already compact.
		if (AllSeen ? Left.empty() : SeenLive == Live) return;
		Released.clear();
		bool kept = false;
		for (const uint32_t slot : Left) {
			if (slot >= Entries.size() || !Entries[slot].Occupied) continue;
			if (Entries[slot].Seen == Frame)
				kept = true;
			else
				Release(slot);
		}
		// Whoever let go of it does not cover everything as long as another view shows it.
		if (kept) Membership = NextGeneration();
		Left.clear();
		// Exactly `Live - SeenLive` entries are unseen, so the scan stops once
		// they are all released. From the back, where recent churn usually sits.
		uint32_t unseen = AllSeen ? 0 : Live - SeenLive;
		if (unseen > 0) Membership = NextGeneration();
		for (uint32_t slot = static_cast<uint32_t>(Entries.size()); slot-- > 0 && unseen > 0;) {
			Entry &entry = Entries[slot];
			if (!entry.Occupied || entry.Seen == Frame) {
				continue;
			}
			Release(slot);
			unseen--;
		}
		FormerGeneration = CurrentGeneration;
		if (!Released.empty()) CurrentGeneration = NextGeneration();

		while (!Entries.empty() && !Entries.back().Occupied) {
			Entries.pop_back();
			Packed.pop_back();
			Writes.pop_back();
		}
		const size_t removed = std::erase_if(Dirty, [&](uint32_t slot) {
			return slot >= Entries.size() || !Entries[slot].Occupied;
		});
		if (removed > 0) RangesReady = false;
	}

	void InstanceResidency::MarkAllDirty() {
		FullRowsDirty = true;
		for (uint32_t slot = 0; slot < Entries.size(); slot++) {
			if (Entries[slot].Occupied) {
				MarkDirty(slot);
			}
		}
	}

	void InstanceResidency::AcknowledgeDirty() {
		// Most rows have the mesh of the one before.
		uint32_t mesh = 0;
		uint32_t *staged = nullptr;
		for (const uint32_t slot : Dirty) {
			if (slot < Entries.size()) {
				const Entry &entry = Entries[slot];
				if (entry.Occupied && entry.Mesh.IsValid()) {
					if (staged == nullptr || entry.Mesh.Id() != mesh) {
						mesh = entry.Mesh.Id();
						staged = &StagedByMesh[mesh];
					}
					++*staged;
				}
				Entries[slot].Dirty = false;
			}
		}
		Dirty.clear();
		Ranges.clear();
		RangesReady = true;
		FullRowsDirty = false;
	}

	std::span<const InstanceUploadRange> InstanceResidency::DirtyRanges() {
		if (RangesReady) return Ranges;
		Ranges.clear();
		if (Dirty.empty()) {
			RangesReady = true;
			return Ranges;
		}

		// A list of many is put in order by a mark for each slot, in one walk over all marks.
		constexpr size_t SORTED_SHARE = 64;
		if (Dirty.size() > Entries.size() / SORTED_SHARE) {
			std::vector<uint64_t> &marks = DirtyMarks;
			marks.assign(Entries.size() / 64 + 1, 0);
			for (const uint32_t slot : Dirty)
				marks[slot / 64] |= uint64_t(1) << (slot % 64);
			uint32_t count = 0;
			for (size_t word = 0; word < marks.size(); word++)
				for (uint64_t left = marks[word]; left != 0; left &= left - 1)
					Dirty[count++] = uint32_t(word * 64 + std::countr_zero(left));
			Dirty.resize(count);
		} else
			std::sort(Dirty.begin(), Dirty.end());
		uint32_t first = Dirty.front();
		uint32_t previous = first;
		for (size_t index = 1; index < Dirty.size(); index++) {
			const uint32_t slot = Dirty[index];
			if (slot == previous) {
				continue;
			}
			if (slot != previous + 1) {
				Ranges.push_back({first, previous - first + 1});
				first = slot;
			}
			previous = slot;
		}
		Ranges.push_back({first, previous - first + 1});
		RangesReady = true;
		return Ranges;
	}

	const GpuInstance &InstanceResidency::Row(uint32_t slot) const {
		return Packed[slot];
	}

	std::vector<AssetInstanceRows> InstanceResidency::AssetRows() const {
		std::unordered_map<uint32_t, AssetInstanceRows> rows;
		for (const Entry &entry : Entries) {
			if (!entry.Occupied || !entry.Mesh.IsValid()) {
				continue;
			}
			auto [found, inserted] = rows.try_emplace(entry.Mesh.Id());
			if (inserted) {
				found->second.Mesh = entry.Mesh;
			}
			found->second.Resident++;
		}
		for (const auto &[id, staged] : StagedByMesh) {
			auto [found, inserted] = rows.try_emplace(id);
			if (inserted) {
				found->second.Mesh = core::Name::FromId(id);
			}
			found->second.Staged += staged;
		}

		std::vector<AssetInstanceRows> result;
		result.reserve(rows.size());
		for (const auto &[id, row] : rows) {
			(void)id;
			result.push_back(row);
		}
		return result;
	}

	void InstanceResidency::MarkDirty(uint32_t slot) {
		Entry &entry = Entries[slot];
		if (entry.Dirty) {
			return;
		}
		entry.Dirty = true;
		Dirty.push_back(slot);
		RangesReady = false;
	}
}
