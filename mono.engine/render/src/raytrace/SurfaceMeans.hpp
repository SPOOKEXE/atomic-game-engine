#pragma once

// The average colour of parts that wear a surface shader, for rays.
//
// A ray cannot run a part's shader. So the first time a scene of rays holds a part
// with one, the part is drawn from its six sides into small images with the shader
// it has in the picture, and their average is read back a few frames later. A
// shader that reads the position, the vertex channels or a set of layers is as
// right as one that reads the UVs.
//
// `RayScene` asks and wears the answers. One batch is on its way at a time.
//
// @tier L12 · client

#include "RendererAccess.hpp"

#include <SDL3/SDL_gpu.h>
#include <glm/vec3.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace engine::render {
	class SurfaceMeans {
	  public:
		// The most averages one batch makes.
		static constexpr uint32_t BATCH = 32;
		// The images of a batch: a row of six sides for each subject.
		static constexpr uint32_t SIDES = 6, SIDE_PIXELS = 32;

		struct Subject {
			uint64_t Key = 0;
			// The same for surfaces that differ in their values alone, which may
			// change every frame.
			uint64_t Kind = 0;
			// Into the rows the frame draws.
			uint32_t Row = 0;
		};
		// What became of a key. A surface that could not be drawn has no colour and is
		// not asked for again.
		struct Answer {
			std::optional<glm::vec3> Colour;
		};

		// The answer to a key, or null while there is none.
		const Answer *Find(uint64_t key) const;
		// The last colour a surface of a kind had.
		std::optional<glm::vec3> Like(uint64_t kind) const;

		// Whether nothing is on its way, so that `Draw` would take a batch.
		bool Free() const {
			return Stage == Phase::Free;
		}

		// Draws the first of `wanted`, as many as one frame has time for. Outside any
		// pass, in a frame whose rows are on the device.
		void
		Draw(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command, std::span<const Subject> wanted);

		// Brings a drawn batch a step nearer, without waiting for the device.
		void Collect(RendererAccess::Impl &state);

		// Forgets a batch whose commands never reached the device.
		void Lose(SDL_GPUDevice *device);

		void Release(SDL_GPUDevice *device);

	  private:
		enum class Phase : uint8_t { Free, Drawn, Copying };

		bool Load(RendererAccess::Impl &state);

		std::unordered_map<uint64_t, Answer> Answers;
		std::unordered_map<uint64_t, glm::vec3> Latest;
		std::vector<Subject> Asked;
		// Square metres each side stands for, and none for what was not drawn.
		std::array<std::array<float, SIDES>, BATCH> Areas{};
		Phase Stage = Phase::Free;
		uint64_t DrawnAt = 0;
		// In the order `GBufferTargets` lists them.
		std::array<SDL_GPUTexture *, 8> Images{};
		SDL_GPUTexture *Depth = nullptr;
		SDL_GPUTransferBuffer *Readback = nullptr;
		SDL_GPUFence *Fence = nullptr;
	};
}
