#pragma once

// Beam sampling is independent of the viewer; facing and texture scroll are per-view work.
#include <engine/effects/Ribbon.hpp>

namespace engine::effects::beam_geometry {
	uint32_t PackRibbonRgba(const core::Color3 &colour, float alpha);
	core::Vector3 RibbonSideVector(const core::Vector3 &along, const core::Vector3 &toEye);
	BeamCadenceCache *PrepareBeamCache(ecs::Store &store);

	// The vertices of one beam: a pair at each end of each segment.
	inline constexpr uint32_t BEAM_VERTICES = (BEAM_SEGMENTS + 1) * 2;

	// How often the shape of a beam is followed, or null for one that is built anew each time.
	const scene::UpdateCadence *
	CadenceOf(const ecs::Store &store, const BeamCadenceCache *cache, ecs::Entity entity);

	// Writes the `BEAM_VERTICES` of a beam between two places. Touches nothing else, so any
	// thread may call it.
	void BuildBeam(
		const Beam &beam,
		const core::CFrame &start,
		const core::CFrame &finish,
		const core::Vector3 &eye,
		float elapsed,
		std::span<RibbonVertex> output
	);

	// The same for a beam with a cadence, from the shape in the cache where that is still due.
	//
	// @return False for a beam that is not drawn, because its source is no beam.
	bool BuildCadencedBeam(
		ecs::Store &store,
		BeamCadenceCache &cache,
		ecs::Entity entity,
		const Beam &beam,
		const scene::UpdateCadence &policy,
		const core::Vector3 &eye,
		float elapsed,
		std::span<RibbonVertex> output
	);
}
