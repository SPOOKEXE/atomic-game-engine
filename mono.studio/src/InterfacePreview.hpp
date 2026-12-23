#pragma once

// What a viewport does with the 2D particle emitters of the interface it shows.

#include <engine/ecs/StoreFwd.hpp>
#include <engine/effects/InterfaceParticles.hpp>
#include <engine/gui/DrawList.hpp>

#include <cstdint>

namespace studio {

	enum class InterfacePreview : uint8_t {
		Hidden,	 // `Particle Emitters` is off, in the menu or for this client.
		Held,	 // A paused world: the particles stay as they are.
		Playing, // A world being edited, or one that runs.
	};

	// @param shown   Whether the viewport shows particles at all.
	// @param playing Whether the world was started, or is the copy of one that was.
	// @param active  Whether it runs now, and is not paused.
	constexpr InterfacePreview InterfacePreviewOf(bool shown, bool playing, bool active) {
		if (!shown) return InterfacePreview::Hidden;
		return playing && !active ? InterfacePreview::Held : InterfacePreview::Playing;
	}

	// Brings `particles` up to date with the compiled interface `list`.
	//
	// @param signature `list`'s signature.
	// @param seconds   The clock the particles live by.
	// @return Whether the interface has to be drawn again.
	bool PreviewInterfaceParticles(
		engine::ecs::Store &store,
		const engine::gui::DrawList &list,
		uint64_t signature,
		double seconds,
		InterfacePreview preview,
		engine::effects::InterfaceParticleFrame &particles
	);
}
