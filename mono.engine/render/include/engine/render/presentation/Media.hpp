#pragma once

// What one picture needs to draw the fog volumes of a world: which way it looks, and the
// light of the lamps that are over the frame's light cap.
//
// @tier L12 · client

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Color3.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/render/SceneLight.hpp>
#include <engine/scene/Volume.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace engine::graph {
	struct Frustum;
}

namespace engine::scene {
	struct Camera;
}

namespace engine::render {
	// How `scene::ResolveVolumes` is told about a picture.
	//@{
	scene::VolumeSight VolumeSightOf(const core::Vector3 &eye, const graph::Frustum &frustum);
	scene::VolumeSight
	VolumeSightOf(const core::CFrame &frame, const scene::Camera &camera, float aspectRatio);
	//@}

	// The light many lamps scatter in fog, as one colour for each cell of a grid.
	//
	// A frame has `MAX_SCENE_LIGHTS` lamps that light everything. A hall can hold hundreds, and
	// fog shows every one of them. The rest go in here, without shadows and as soft as a cell
	// is wide. The fog reads one place of it however many lamps there are.
	struct LampGlow {
		// Cells along each axis. The fog around the eye is what matters, and it is flat.
		static constexpr std::array<int, 3> CELLS{32, 8, 32};
		static constexpr size_t COUNT = size_t(CELLS[0]) * CELLS[1] * CELLS[2];
		static constexpr float CELL_METRES = 8.0f;

		// The corner of the first cell. It lies on whole cells of the world, so the grid moves
		// along with the eye and the light in it does not.
		core::Vector3 Minimum;
		// Shared-exponent colours (`glm::packF3x9_E1x5`), X fastest and Z slowest.
		std::vector<uint32_t> Light;
		// Of the two above, for the key of a kept picture.
		uint64_t Signature = 0;
	};

	// Keeps one camera's `LampGlow` and changes only what the lamps that came or went lit.
	class LampGlowField {
	  public:
		// @param lamps The world's lamps that are not in the frame's own list, in any order.
		// @param volumes The volumes the picture draws. Without any there is nothing to light.
		// @param eye Where the picture is taken from.
		// @return The grid, the same one while nothing changed. Null without fog or lamps in it.
		std::shared_ptr<const LampGlow> Update(
			std::span<const SceneLight> lamps,
			std::span<const scene::VolumeState> volumes,
			const core::Vector3 &eye
		);

	  private:
		// The part of a `SceneLight` that fog can see.
		struct Lamp {
			core::Vector3 Position;
			float Range = 0.0f;
			core::Color3 Colour;
			core::Vector3 Direction;
			float ConeCosine = -1.0f;
		};
		// Whole steps of light, so that taking a lamp out leaves exactly what was there before it.
		using Steps = std::array<int64_t, 3>;

		static bool Before(const Lamp &left, const Lamp &right);
		void Add(const Lamp &lamp, int64_t sign);

		core::Vector3 Minimum;
		// Sorted by `Before`.
		std::vector<Lamp> Held;
		std::vector<Steps> Sums;
		std::shared_ptr<const LampGlow> Published;
	};
}
