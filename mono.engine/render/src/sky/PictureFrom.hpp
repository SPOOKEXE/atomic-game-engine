#pragma once

// A picture within a view, seen from an eye of its own: a mirror's, or the far side of a doorway.

#include "../RendererState.hpp"
#include "AirModel.hpp"

#include <SDL3/SDL_gpu.h>

namespace engine::render {
	// While one lives, all that is drawn has the round body and the air of that eye, and lays the air
	// before itself. Does nothing in a flat world, where every place is alike.
	class PictureFrom {
	  public:
		// @param command Of a pass that is open already, whose block of the wide maps is pushed again.
		PictureFrom(
			RendererAccess::Impl &state,
			const scene::WorldLighting &lighting,
			const core::Vector3 &eye,
			SDL_GPUCommandBuffer *command = nullptr
		)
			: State(state), Differs(lighting.EnvironmentState.Planets.Any()) {
			if (!Differs) return;
			Before = state.Place;
			PlaceRows rows = PlaceRowsOf(lighting, eye).WithAirBefore();
			// How low the ground of the same body goes.
			if (rows.Head[0].w == Before.Head[0].w) rows.Head[7].w = Before.Head[7].w;
			state.UsePlace(rows);
			if (command != nullptr)
				SDL_PushGPUFragmentUniformData(command, 2, &state.Beams, sizeof(state.Beams));
		}
		PictureFrom(const PictureFrom &) = delete;
		PictureFrom &operator=(const PictureFrom &) = delete;
		~PictureFrom() {
			if (Differs) State.UsePlace(Before);
		}

	  private:
		RendererAccess::Impl &State;
		const bool Differs;
		PlaceRows Before;
	};
}
