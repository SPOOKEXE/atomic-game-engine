#pragma once

// One headless device for the benchmarks that print a table of passes for a person to read.

#include <engine/render/Renderer.hpp>

#include <SDL3/SDL.h>

#include <source_location>
#include <stdexcept>
#include <string>

namespace engine::render::bench {
	// Ends the benchmark where something it cannot do without is missing.
	inline void Need(bool there, std::source_location at = std::source_location::current()) {
		if (!there)
			throw std::runtime_error(
				std::string(at.file_name()) + ":" + std::to_string(at.line()) + ": " + SDL_GetError()
			);
	}

	struct CostDevice {
		bool VideoReady = SDL_Init(SDL_INIT_VIDEO);
		Renderer Render;

		void Initialise() {
			Need(VideoReady);
			Need(Render.Initialise(nullptr));
			Need(Render.IsHeadless());
		}
		~CostDevice() {
			Render.Shutdown();
			if (VideoReady) SDL_QuitSubSystem(SDL_INIT_VIDEO);
		}
	};
}
