#include <engine/render/capture/VisibilityObservation.hpp>

namespace engine::render {

	const char *Describe(VisibilityState state) {
		switch (state) {
		case VisibilityState::Unavailable:
			return "unavailable";
		case VisibilityState::SubmittedOpaqueOrMasked:
			return "submitted-opaque-or-masked";
		case VisibilityState::SubmittedBlended:
			return "submitted-blended";
		case VisibilityState::FrustumCulled:
			return "frustum-culled";
		case VisibilityState::DepthOccluded:
			return "depth-occluded";
		case VisibilityState::GpuIndirectCandidate:
			return "gpu-indirect-candidate";
		}
		return "unavailable";
	}

	const char *Describe(VisibilityCause cause) {
		switch (cause) {
		case VisibilityCause::Unavailable:
			return "unavailable";
		case VisibilityCause::OpaqueOrMaskedDraw:
			return "opaque-or-masked-draw";
		case VisibilityCause::BlendedDraw:
			return "blended-draw";
		case VisibilityCause::Frustum:
			return "frustum";
		case VisibilityCause::ExactDepth:
			return "exact-depth";
		case VisibilityCause::GpuIndirectEligibility:
			return "gpu-indirect-eligibility";
		}
		return "unavailable";
	}

	void VisibilityObservations::Begin(uint64_t frame, size_t viewSlot, core::Name world) {
		Frame = frame;
		ViewSlot = viewSlot;
		ViewWorld = world;
		Active = true;
		Promised = 0;
		Count = 0;
		OverflowCount = 0;
		Dropped = 0;
		DroppedExact = true;
		Index.fill(-1);
		OverflowIndex.fill(-1);
	}

	bool VisibilityObservations::Begin(
		uint64_t frame,
		size_t viewSlot,
		core::Name world,
		std::span<const scene::DrawInstance> rows,
		uint64_t revision
	) {
		if (revision != 0 && revision == Promised && rows.data() == PromisedRows &&
			rows.size() == PromisedCount && world == ViewWorld) {
			Frame = frame;
			ViewSlot = viewSlot;
			Active = true;
			for (VisibilityObservation &row : std::span(Rows).first(Count)) {
				row.State = VisibilityState::Unavailable;
				row.Cause = VisibilityCause::Unavailable;
			}
			return true;
		}
		Begin(frame, viewSlot, world);
		PromisedRows = rows.data();
		PromisedCount = rows.size();
		Promised = revision;
		return false;
	}

	void VisibilityObservations::Invalidate() {
		// The entities stay, for a `Begin` that is promised the same ones.
		Active = false;
	}

	size_t VisibilityObservations::Hash(core::Name world, uint64_t entity) {
		uint64_t key = (static_cast<uint64_t>(world.Id()) << 32) ^ entity;
		key ^= key >> 33;
		key *= 0xff51afd7ed558ccdULL;
		key ^= key >> 33;
		return static_cast<size_t>(key);
	}

	void VisibilityObservations::Observe(const scene::DrawInstance &instance) {
		if (!Active || instance.Source == 0) return;
		const core::Name world = instance.SourceWorld.IsValid() ? instance.SourceWorld : ViewWorld;
		size_t slot = Hash(world, instance.Source) % Index.size();
		for (size_t probe = 0; probe < Index.size(); probe++) {
			const int32_t rowIndex = Index[slot];
			if (rowIndex < 0) {
				if (Count == Rows.size()) {
					size_t overflowSlot = Hash(world, instance.Source) % OverflowIndex.size();
					for (size_t omitted = 0; omitted < OverflowIndex.size(); omitted++) {
						const int32_t existing = OverflowIndex[overflowSlot];
						if (existing < 0) {
							if (OverflowCount == Overflow.size()) {
								DroppedExact = false;
								return;
							}
							Overflow[OverflowCount] = VisibilityObservation{world, instance.Source};
							OverflowIndex[overflowSlot] = static_cast<int32_t>(OverflowCount++);
							Dropped++;
							return;
						}
						if (Overflow[static_cast<size_t>(existing)].World == world &&
							Overflow[static_cast<size_t>(existing)].Entity == instance.Source)
							return;
						overflowSlot = (overflowSlot + 1) % OverflowIndex.size();
					}
					DroppedExact = false;
					return;
				}
				Rows[Count] = VisibilityObservation{world, instance.Source};
				Index[slot] = static_cast<int32_t>(Count);
				Count++;
				return;
			}
			const VisibilityObservation &row = Rows[static_cast<size_t>(rowIndex)];
			if (row.World == world && row.Entity == instance.Source) return;
			slot = (slot + 1) % Index.size();
		}
	}

	int32_t VisibilityObservations::PlaceOf(const scene::DrawInstance &instance) const {
		if (!Active || instance.Source == 0) return -1;
		const core::Name world = instance.SourceWorld.IsValid() ? instance.SourceWorld : ViewWorld;
		size_t slot = Hash(world, instance.Source) % INDEX_CAPACITY;
		// Half of the index is always free, so the walk ends.
		for (int32_t at = Index[slot]; at >= 0; at = Index[slot]) {
			const VisibilityObservation &row = Rows[static_cast<size_t>(at)];
			if (row.World == world && row.Entity == instance.Source) return at;
			slot = (slot + 1) % INDEX_CAPACITY;
		}
		return -1;
	}

	void VisibilityObservations::Submitted(const scene::DrawInstance &instance) {
		Submitted(PlaceOf(instance), scene::IsTransparent(instance));
	}
	void VisibilityObservations::Submitted(int32_t place, bool blended) {
		if (place < 0) return;
		VisibilityObservation &row = Rows[static_cast<size_t>(place)];
		row.State = blended ? VisibilityState::SubmittedBlended : VisibilityState::SubmittedOpaqueOrMasked;
		row.Cause = blended ? VisibilityCause::BlendedDraw : VisibilityCause::OpaqueOrMaskedDraw;
	}

	void VisibilityObservations::GpuIndirectCandidate(const scene::DrawInstance &instance) {
		GpuIndirectCandidate(PlaceOf(instance));
	}
	void VisibilityObservations::GpuIndirectCandidate(int32_t place) {
		if (place < 0) return;
		VisibilityObservation &row = Rows[static_cast<size_t>(place)];
		if (row.State != VisibilityState::Unavailable) return;
		row.State = VisibilityState::GpuIndirectCandidate;
		row.Cause = VisibilityCause::GpuIndirectEligibility;
	}

	void VisibilityObservations::FrustumCulled(const scene::DrawInstance &instance) {
		FrustumCulled(PlaceOf(instance));
	}
	void VisibilityObservations::FrustumCulled(int32_t place) {
		if (place < 0) return;
		VisibilityObservation &row = Rows[static_cast<size_t>(place)];
		if (row.State == VisibilityState::SubmittedOpaqueOrMasked ||
			row.State == VisibilityState::SubmittedBlended)
			return;
		row.State = VisibilityState::FrustumCulled;
		row.Cause = VisibilityCause::Frustum;
	}

	VisibilitySnapshot VisibilityObservations::Snapshot() const {
		VisibilitySnapshot snapshot;
		if (!Active) return snapshot;
		snapshot.Frame = Frame;
		snapshot.ViewSlot = ViewSlot;
		snapshot.World = ViewWorld;
		snapshot.Valid = true;
		snapshot.Dropped = Dropped;
		snapshot.DroppedExact = DroppedExact;
		snapshot.Observations.assign(Rows.begin(), Rows.begin() + Count);
		return snapshot;
	}
}
