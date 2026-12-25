#pragma once

// One authored shader's device programs and pipelines, described first and built
// after, so that all the shaders a frame brings are built side by side.
//
// The renderer's thread describes, `RunAll` builds on the job pool and waits, the
// renderer's thread installs. A build touches nothing but its own rows.
//
// Read in the vendored Vulkan backend: shader and pipeline creation share only the
// layout caches, which SDL locks. A pipeline counts itself into its shaders while it
// is created, so `Take`, which releases them, comes after the last one.
//
// @tier L12 · client

#include "pipeline/TargetPipelines.hpp"
#include "resources/ShaderAdmission.hpp"
#include "resources/ShaderBinary.hpp"

#include <SDL3/SDL_gpu.h>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine::render {
	class ShaderBuild {
	  public:
		// One shader stage, from SPIR-V or already on the device.
		struct Program {
			// Has to outlive `RunAll`.
			std::span<const uint32_t> Words = {};
			ShaderStage Stage = ShaderStage::Fragment;
			ShaderSlots Slots = {};
			// Follows the shader's name in a refusal, such as " vertex stage".
			std::string_view Suffix = {};
			// Whether to check the names of its samplers, see `AdmitMaterialSamplers`.
			bool Material = false;
			SDL_GPUShader *Shader = nullptr;
			// Whether the shader stays the engine's.
			bool Shared = false;
			// Why it is refused. One that has it from the start is never made.
			std::string Error = {};
		};

		// @param subject What a refusal calls it, such as "shader 'moss'".
		ShaderBuild(SDL_GPUDevice *device, const ShaderBinary &binary, std::string subject)
			: Device(device), Binary(binary), Subject(std::move(subject)) {}

		// @return Where the program is held.
		size_t AddProgram(Program program);
		// Adds a pipeline over two of the programs. The shaders in `info` are ignored.
		//
		// @param slot Where `Take` leaves it. Has to stay where it is until then.
		void AddPipeline(
			TargetPipeline &slot,
			const SDL_GPUGraphicsPipelineCreateInfo &info,
			size_t vertex,
			size_t fragment
		);

		// Builds every program, then every pipeline whose shader was not refused.
		static void RunAll(std::span<ShaderBuild *const> builds);

		// Leaves every pipeline in its slot, or none, and is done with the shaders.
		//
		// @return `false` when something was refused, with the first reason logged.
		bool Take(TargetPipelines &graphics);

	  private:
		struct Pipeline {
			TargetPipeline *Slot = nullptr;
			size_t Vertex = 0;
			size_t Fragment = 0;
			PipelineRecipe Recipe;
			SDL_GPUGraphicsPipeline *Built = nullptr;
			std::string Error;
		};

		void Make(Program &program) const;
		void Make(Pipeline &pipeline) const;
		bool Refused() const;
		bool Accepted() const;

		SDL_GPUDevice *Device = nullptr;
		ShaderBinary Binary;
		std::string Subject;
		std::vector<Program> Programs;
		std::vector<Pipeline> Pipelines;
	};
}
