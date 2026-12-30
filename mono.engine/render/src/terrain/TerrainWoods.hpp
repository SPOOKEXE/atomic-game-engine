#pragma once

// The woods of a round body past the last tree, for `terrain-woods.glsl`: the table of
// `scene::FarWoods` on the device, and over which chunks a shell of crowns is drawn.
//
// @tier L12 · client

#include <engine/scene/planets/FarWoods.hpp>
#include <engine/scene/terrain/RoundGround.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace engine::render {
	// Metres from the eye at which the last crowns have gone, and the woods are only on the ground.
	inline constexpr float WOODS_CROWNED_TO = 20'000.0f;
	// Metres the shell lies over the ground: the giants of the tallest woods.
	inline constexpr float WOODS_SHELL = 64.0f;

	struct TerrainWoodsUniforms {
		static constexpr int BARE_SIDE = 32;

		glm::vec4 Eye{0.0f}, Shift{0.0f}, Table{0.0f}, Sun{0.0f}, Low{0.0f}, Across{0.0f}, Down{0.0f};
		// In the order of `TerrainRulesUniforms::Bodies`.
		std::array<glm::vec4, scene::MAXIMUM_PLANETS / 4> Of{};
		std::array<glm::uvec4, size_t(BARE_SIDE) * BARE_SIDE / 16> Bare{};

		bool operator==(const TerrainWoodsUniforms &) const = default;
	};

	// All zero, which is no woods, for null and on a body too small to have any so far off.
	//
	// @param round       The bodies of the ground.
	// @param eye         Metres from the world's zero.
	// @param focalPixels How many pixels a metre is one metre from the eye.
	// @param sun         Towards it.
	TerrainWoodsUniforms TerrainWoodsFor(
		const scene::FarWoods *woods,
		std::span<const scene::BareSquare> bare,
		const scene::RoundGround *round,
		const scene::PlanetPlace &eye,
		float focalPixels,
		const glm::vec3 &sun
	);

	// Whether a chunk gets the shell whose box is as low and high from the eye.
	bool TerrainMayHaveCrowns(const TerrainWoodsUniforms &woods, const glm::vec3 &low, const glm::vec3 &high);

	// The tables of the worlds that are shown.
	class TerrainWoodPages {
	  public:
		// @return Null where the device refused it. Between passes.
		SDL_GPUTexture *Get(
			SDL_GPUDevice *device, SDL_GPUCommandBuffer *command, const scene::FarWoods &woods, uint64_t frame
		);
		// Lets go of the tables that nobody asked for in `kept` frames.
		void Sweep(SDL_GPUDevice *device, uint64_t frame, uint64_t kept);
		void Release(SDL_GPUDevice *device);

	  private:
		struct Held {
			uint64_t Signature = 0, Seen = 0;
			SDL_GPUTexture *Pages = nullptr;
		};
		std::vector<Held> Tables;
	};
}
