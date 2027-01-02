#pragma once

// The woods of a round body past the last tree, for `terrain-woods.glsl`: the table of
// `scene::FarWoods` on the device, and over which chunks a shell of crowns is drawn.
//
// @tier L12 · client

#include <engine/scene/planets/FarWoods.hpp>
#include <engine/scene/terrain/RoundGround.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/mat4x4.hpp>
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
		// How many cleared places a view shows, those that look widest from its eye.
		static constexpr size_t CLEARED = 16;

		glm::vec4 Eye{0.0f}, Shift{0.0f}, Table{0.0f}, Sun{0.0f}, Low{0.0f}, Across{0.0f}, Down{0.0f};
		// In the order of `TerrainRulesUniforms::Bodies`.
		std::array<glm::vec4, scene::MAXIMUM_PLANETS / 4> Of{};
		std::array<glm::uvec4, size_t(BARE_SIDE) * BARE_SIDE / 16> Bare{};
		std::array<glm::vec4, CLEARED> Cleared{};

		bool operator==(const TerrainWoodsUniforms &) const = default;
	};

	// `TerrainPictureWoods` of `terrain-cover.glsl`: the same for a picture inside a view.
	struct TerrainPictureWoods {
		glm::vec4 Eye{0.0f}, Shift{0.0f}, Table{0.0f}, Sun{0.0f}, Low{0.0f};
		std::array<glm::vec4, scene::MAXIMUM_PLANETS / 4> Of{};
		glm::vec4 Deep{0.0f};
		std::array<glm::vec4, TerrainWoodsUniforms::CLEARED> Cleared{};

		// It has no cleared places until `PickCleared` gives it some.
		//
		// @param woods       What the view has.
		// @param focalPixels How many pixels a metre is one metre from the picture's eye.
		// @param clip        The picture's matrix, with 0 at its near plane.
		TerrainPictureWoods(const TerrainWoodsUniforms &woods, float focalPixels, const glm::mat4 &clip);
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
		std::span<const scene::ClearedPlace> cleared,
		const scene::RoundGround *round,
		const scene::PlanetPlace &eye,
		float focalPixels,
		const glm::vec3 &sun
	);

	// Picks the places without woods that look widest from an eye.
	//
	// @param anchor      What places are measured from, in metres from the world's zero.
	// @param eye         Metres from there.
	// @param focalPixels How many pixels a metre is one metre from the eye.
	// @param nearest     Metres from the eye up to which the trees themselves tell what was felled.
	// @param out         xyz: metres from the anchor. w: the radius.
	// @return How many of `out` were filled.
	size_t PickCleared(
		std::span<const scene::ClearedPlace> cleared,
		const scene::PlanetPlace &anchor,
		const glm::vec3 &eye,
		float focalPixels,
		float nearest,
		std::span<glm::vec4> out
	);

	// Whether a chunk gets the shell whose box is as low and high from the eye.
	//
	// @param woods `TerrainWoodsUniforms::Eye`.
	bool TerrainMayHaveCrowns(const glm::vec4 &woods, const glm::vec3 &low, const glm::vec3 &high);

	// Where on round ground neither crowns nor low plants hide anything that is seen: on ice, in bare desert
	// and under water. Ground there is drawn without looking for them, which costs as much again. Ground
	// cover that hides less than a tenth is not worth that either.
	class TerrainGrowth {
	  public:
		// Takes the tables of these woods, once for each `Signature`.
		void Hold(const scene::FarWoods &woods);
		// Whether anything may grow in a box. It says yes too often, and never no where the tables have more
		// than a hundredth of trees or shrubs or a tenth of ground cover.
		//
		// @param low  Metres from the world's zero.
		// @threadsafe once held
		bool
		May(const scene::RoundGround &round,
			const scene::PlanetPlace &low,
			const scene::PlanetPlace &high) const;
		uint64_t Signature() const {
			return Of;
		}

	  private:
		uint64_t Of = 0;
		uint32_t Planets = 0;
		// For each texel of a page of each table whether anything grows there.
		std::vector<bool> Any;
	};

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
