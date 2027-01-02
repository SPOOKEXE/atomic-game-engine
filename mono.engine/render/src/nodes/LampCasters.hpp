#pragma once

// Which casters a local light's shadow map draws: those within its reach, and of these
// for each face the ones that face sees and that cover a texel of it. What bends on the device or is moved
// there has no box that holds it and is always drawn.

#include "RendererAccess.hpp"
#include "RendererState.hpp"

#include <glm/mat4x4.hpp>
#include <glm/vec4.hpp>

#include <cstdint>
#include <span>
#include <vector>

namespace engine::render {
	class LampCasters {
	  public:
		struct Range {
			uint32_t First = 0, Count = 0;
		};

		// Looks through the casters of a view once: `reflected` slots from zero and
		// `surface` from `surfaceFirst`.
		// @param positionAndRange As in `LightUniforms::Position`.
		// @param texels           Along a side of the map each face is drawn into.
		LampCasters(
			RendererAccess::Impl &state,
			uint32_t reflected,
			uint32_t surfaceFirst,
			uint32_t surface,
			const glm::vec4 &positionAndRange,
			uint32_t texels
		);

		// The slots one face draws, in their order. Equal things stay in one range, so
		// that they stay one draw, over a small gap of what the face does not see.
		// @param viewProjection From `LocalShadowFace`.
		// @return Good until the next call.
		std::span<const Range> In(const glm::mat4 &viewProjection);

	  private:
		RendererAccess::Impl &State;
		// The first slot past the first of the two blocks. No range crosses it.
		uint32_t Reflected, Texels;
		// The slots in reach. The top bit is set in those always drawn.
		std::vector<uint32_t> Slots;
		std::vector<Range> Ranges;
	};
}
