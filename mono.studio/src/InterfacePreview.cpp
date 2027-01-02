#include "InterfacePreview.hpp"

namespace studio {

	bool PreviewInterfaceParticles(
		engine::ecs::Store &store,
		const engine::gui::DrawList &list,
		uint64_t signature,
		double seconds,
		InterfacePreview preview,
		engine::effects::InterfaceParticleFrame &particles
	) {
		if (preview == InterfacePreview::Hidden) {
			const bool drawn = !particles.Runs.empty();
			particles = {};
			return drawn;
		}
		if (preview == InterfacePreview::Held) {
			engine::effects::CollectInterfaceParticles(store, list, signature, particles);
			return false;
		}
		return engine::effects::AdvanceInterfaceParticles(store, list, signature, seconds, particles);
	}
}
