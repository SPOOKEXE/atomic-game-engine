#pragma once

// What a drawing cloud's `Clouds` and `CloudCompute` lay over the canonical
// weather field it draws. Presentation only: the field, CPU samples, events
// and residency never see it. Each value is relative to the default
// `CloudCompute`, so a cloud left at its defaults draws the field unchanged.

#include <engine/scene/environment/Atmosphere.hpp>

#include <glm/vec4.hpp>

#include <cstdint>

namespace engine::render {

	struct WeatherLook {
		// The drawn layer is the canonical one moved and stretched vertically:
		// canonical y = presented y * x + y. z and w are the drawn base and top
		// in metres. `CloudCompute.Height` scales the base and
		// `CloudCompute.Thickness` the thickness.
		glm::vec4 Vertical{1.0f, 0.0f, 0.0f, 0.0f};
		// Sub-cell texture: x scales its period (`CloudCompute.CellSize`), y
		// its strength (`CloudCompute.Detail`), zw drift it in metres with the
		// cloud's own wind (`Clouds.WindSpeed` along `Clouds.WindDirection`),
		// wrapped where the texture repeats so the drift never jumps.
		glm::vec4 Texture{1.0f, 1.0f, 0.0f, 0.0f};
		// Mixed into the texture's hash; zero for the default `CloudCompute.Seed`.
		uint32_t SeedKey = 0;
		// The `CloudComputeShader` presentation profile.
		uint32_t Profile = 0;
		// `CloudCompute.Scattering`: how far light spreads through the cloud.
		float Scattering = 0.0f;

		// The canonical height a drawn height reads the field at.
		[[nodiscard]] float Canonical(float presented) const {
			return presented * Vertical.x + Vertical.y;
		}
	};

	// The look `environment`'s cloud lays over the weather layer `controls`.
	[[nodiscard]] WeatherLook
	WeatherLookOf(const scene::Environment &environment, const scene::WeatherCompute &controls);
}
