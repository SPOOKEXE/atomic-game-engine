#pragma once

// Which casters each map of the sun draws in a large world, whose near map covers
// only the eye's surroundings and whose far map has texels of many metres.
//
// The picked rows of both maps lie side by side in one index stream, so a run of
// equal things stays one draw however many of them a map leaves out. `DrawSlots`
// reads it as `SlotPicks`. A part of a few texels of the far map that has an impostor
// casts that in place of its mesh.

#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "impostor/PartImpostors.hpp"

#include <glm/mat4x4.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::render {
	struct View;

	class SunCasters {
	  public:
		// The caster slots of a view: `Reflected` from zero, and `Surface` from
		// `SurfaceFirst`.
		struct Slots {
			uint32_t Reflected = 0, SurfaceFirst = 0, Surface = 0;
		};
		struct Map {
			glm::mat4 Light{1.0f};
			uint32_t Texels = 0;
			// Texels a thing must span to be drawn.
			float Least = 0.0f;
		};

		// A thing under one texel of the far map covers no more than one of them, and
		// which one flickers with every change of the map.
		float FarTexels = 1.0f;

		SunCasters() = default;
		SunCasters(const SunCasters &) = delete;
		SunCasters &operator=(const SunCasters &) = delete;
		~SunCasters();

		// Picks and uploads the rows of both maps. Outside any pass.
		//
		// @return `false` when there is nothing to draw by, and every caster has to be.
		bool Record(
			RendererAccess::Impl &state,
			const View &view,
			SDL_GPUCommandBuffer *command,
			const Slots &slots,
			const Map &nearMap,
			const Map &farMap
		);

		const SlotPicks &Near() const {
			return Picks[0];
		}
		const SlotPicks &Far() const {
			return Picks[1];
		}

	  private:
		SDL_GPUDevice *Device = nullptr;
		SDL_GPUBuffer *Buffer = nullptr;
		SDL_GPUTransferBuffer *Transfer = nullptr;
		uint32_t Capacity = 0;
		// Per slot, a bit for each map that draws its mesh.
		std::vector<uint8_t> Drawn;
		// Per slot, the look the far map draws in its place.
		std::vector<uint32_t> Looks;
		std::vector<PartImpostors::ShadowRow> Cast;
		std::vector<uint32_t> Rows;
		std::array<std::vector<uint32_t>, 2> Before;
		std::array<SlotPicks, 2> Picks;

		bool Reserve(uint32_t rows);
	};
}
