#pragma once

// One authored shader's device programs and pipelines, described first and built
// after, so that all the shaders a frame brings are built side by side.
//
// The renderer's thread describes, `RunAll` builds on the job pool and waits, or
// `RunBehind` builds on background tasks while the renderer goes on, and the
// renderer's thread installs. A build touches nothing but its own rows.
//
// Read in the vendored Vulkan backend: shader and pipeline creation share only the
// layout caches, which SDL locks, with each other and with a thread that records and
// submits. Releasing is under a lock too, and what a submitted command buffer uses is
// destroyed after it. A pipeline counts itself into its shaders while it is created,
// so a shader is released after the last one, the engine's own among them.
//
// @tier L12 · client

#include "pipeline/SharedWork.hpp"
#include "pipeline/TargetPipelines.hpp"
#include "resources/ShaderAdmission.hpp"
#include "resources/ShaderBinary.hpp"

#include <engine/parallel/Tasks.hpp>

#include <SDL3/SDL_gpu.h>

#include <cstdint>
#include <memory>
#include <optional>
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
			// Has to outlive the building.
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
			// What `surfacePoint` is in it: whether it draws the pieces of a scattered surface,
			// one to a quad, and nothing else. See `SettleConstants`.
			bool Points = false;
			// Whether the rest is worth having without it. Its pipelines are then left null.
			bool Optional = false;
			// One of the engine's own instead of `Words`, such as "opaque.vert". It is read and
			// compiled where the building is done. Has to outlive that.
			std::string_view Name = {};
		};

		// @param subject What a refusal calls it, such as "shader 'moss'".
		ShaderBuild(SDL_GPUDevice *device, const ShaderBinary &binary, std::string subject)
			: Device(device), Binary(binary), Subject(std::move(subject)) {}

		// Releases what was built and never taken, on whichever thread that is.
		~ShaderBuild();
		ShaderBuild(ShaderBuild &&) = default;
		ShaderBuild &operator=(ShaderBuild &&other) noexcept;

		// A program of the engine's own.
		static Program
		BuiltIn(std::string_view name, ShaderStage stage, const ShaderSlots &slots, bool optional = false) {
			return {.Stage = stage, .Slots = slots, .Suffix = name, .Optional = optional, .Name = name};
		}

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
		// Adds a compute pipeline of 8 by 8 texels a group, which is a program and a pipeline in
		// one. One that is refused is logged and left null, and the rest is had without it.
		//
		// @param words Has to outlive the building.
		// @param slot As for `AddPipeline`.
		void
		AddCompute(SDL_GPUComputePipeline *&slot, std::span<const uint32_t> words, const ShaderSlots &slots);
		// Has every pipeline added for the formats `kept` built for `stored` as well, so
		// that installing it leaves none to build. One the device refuses is left out.
		void AddTwins(TargetFormats kept, TargetFormats stored);

		// Builds every program, then every pipeline whose shader was not refused.
		static void RunAll(std::span<ShaderBuild *const> builds);

		// Does the same on tasks of `scope`, a pipeline each. The scope has to end before the
		// device does, and before any shader of the engine's own that the build names.
		//
		// @param build Kept by the tasks, with whatever owns it. `Tried` says when it is
		//              ready for `Take`, and nothing else of it is touched before.
		static void RunBehind(parallel::TaskScope &scope, const std::shared_ptr<ShaderBuild> &build);

		// Whether all of a build that runs behind was tried.
		bool Tried() const {
			return Behind.Done();
		}

		// Returns once every one of `builds`, which run behind, was tried. The job pool does
		// what no task has begun, so other work behind the frame is not waited for.
		static void Finish(std::span<const std::shared_ptr<ShaderBuild>> builds);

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
			// The row this is a twin of, or its own.
			size_t Of = 0;
		};

		struct Compute {
			SDL_GPUComputePipeline **Slot = nullptr;
			std::span<const uint32_t> Words;
			ShaderSlots Slots;
			SDL_GPUComputePipeline *Built = nullptr;
			std::string Error;
		};

		void Make(Program &program) const;
		void Make(Pipeline &pipeline) const;
		void Make(Compute &compute) const;
		// The words as the device takes them, translated into `translated` for Metal.
		//
		// @return Nothing when they cannot be translated, with `error` saying why.
		std::optional<std::span<const Uint8>>
		CodeOf(std::span<const uint32_t> words, std::string &translated, std::string &error) const;
		// Whether both shaders of a pipeline are there.
		bool Ready(const Pipeline &pipeline) const;
		// One piece of `Behind` that the caller took: a program, or after them a pipeline, or
		// after those a compute pipeline.
		void MakePiece(size_t piece);
		bool Refused() const;
		bool Accepted() const;

		SDL_GPUDevice *Device = nullptr;
		ShaderBinary Binary;
		std::string Subject;
		std::vector<Program> Programs;
		std::vector<Pipeline> Pipelines;
		std::vector<Compute> Computes;
		// The programs, the pipelines and then the compute pipelines, once this runs behind.
		SharedWork Behind;
	};
}
