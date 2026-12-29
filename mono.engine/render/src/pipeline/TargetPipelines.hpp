#pragma once

// One pipeline recipe, drawn into whatever formats a graph's targets have.
//
// SDL_GPU bakes the attachment formats into a pipeline, and a document may ask
// for any precision its ports allow. So a pass names a pipeline built for the
// formats the engine's own documents use, and `TargetPipelines::For` answers the
// twin for the formats of the pass that is open. The twin is the same recipe with
// other formats, built the first time it is asked for and kept until the recipe
// is released.
//
// Used only by the thread that owns the renderer. `Keep` takes a pipeline another
// thread built from a `PipelineRecipe`.

#include <SDL3/SDL_gpu.h>

#include <cstdint>
#include <memory>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

namespace engine::render {

	// The format of every attachment a pass writes, seven bits each: up to eight
	// colours in order, then depth. Two passes a pipeline can serve alike have
	// equal values, so checking costs one compare.
	using TargetFormats = uint64_t;

	inline constexpr uint32_t TARGET_FORMAT_BITS = 7;
	inline constexpr uint32_t MAXIMUM_TARGET_COLOURS = 8;
	static_assert(SDL_GPU_TEXTUREFORMAT_ASTC_12x12_FLOAT < 1 << TARGET_FORMAT_BITS);

	// @param colours Each colour attachment, in order. At most eight.
	// @param depth   The depth attachment, or invalid for none.
	constexpr TargetFormats PackTargetFormats(
		std::span<const SDL_GPUTextureFormat> colours,
		SDL_GPUTextureFormat depth = SDL_GPU_TEXTUREFORMAT_INVALID
	) {
		TargetFormats packed = static_cast<TargetFormats>(depth)
							   << (MAXIMUM_TARGET_COLOURS * TARGET_FORMAT_BITS);
		for (size_t index = 0; index < colours.size(); ++index)
			packed |= static_cast<TargetFormats>(colours[index]) << (index * TARGET_FORMAT_BITS);
		return packed;
	}

	constexpr TargetFormats PackTargetFormats(
		SDL_GPUTextureFormat colour, SDL_GPUTextureFormat depth = SDL_GPU_TEXTUREFORMAT_INVALID
	) {
		return PackTargetFormats(std::span(&colour, 1), depth);
	}

	// The formats of a pass that writes depth alone.
	constexpr TargetFormats PackDepthFormat(SDL_GPUTextureFormat depth) {
		return PackTargetFormats(std::span<const SDL_GPUTextureFormat>{}, depth);
	}

	// The formats a pipeline description was written for.
	TargetFormats TargetFormatsOf(const SDL_GPUGraphicsPipelineCreateInfo &info);

	// A device pipeline and the formats it was built for. Null when it was never
	// built, and usable wherever SDL takes a pipeline.
	struct TargetPipeline {
		SDL_GPUGraphicsPipeline *Handle = nullptr;
		TargetFormats Formats = 0;

		operator SDL_GPUGraphicsPipeline *() const {
			return Handle;
		}
	};

	// A pipeline's description with the arrays it points at, so it can be kept, or
	// built by another thread. Moves, because a copy would point into the original.
	struct PipelineRecipe {
		PipelineRecipe() = default;
		explicit PipelineRecipe(const SDL_GPUGraphicsPipelineCreateInfo &info);
		PipelineRecipe(PipelineRecipe &&) = default;
		PipelineRecipe &operator=(PipelineRecipe &&) = default;

		SDL_GPUGraphicsPipelineCreateInfo Info{};
		std::vector<SDL_GPUVertexBufferDescription> Buffers;
		std::vector<SDL_GPUVertexAttribute> Attributes;
		std::vector<SDL_GPUColorTargetDescription> Targets;
		// The same recipe built for other formats.
		std::vector<std::pair<TargetFormats, SDL_GPUGraphicsPipeline *>> Twins;
		// The pipeline that draws the same triangles as their edges, once `Lines` was asked.
		TargetPipeline Edges;

		// This recipe for other formats, without its twins.
		PipelineRecipe For(TargetFormats formats) const;
	};

	class TargetPipelines {
	  public:
		TargetPipelines() = default;
		TargetPipelines(const TargetPipelines &) = delete;
		TargetPipelines &operator=(const TargetPipelines &) = delete;

		// Names the device pipelines are built on. Before any other call.
		void Open(SDL_GPUDevice *device) {
			Device = device;
		}

		// Builds a pipeline and keeps its recipe. The arrays `info` points at may
		// go after this returns, and its shaders may be handed to `ReleaseShader`.
		//
		// @return A null pipeline when the device refuses, with `SDL_GetError` set.
		TargetPipeline Create(const SDL_GPUGraphicsPipelineCreateInfo &info) {
			return Create(info, TargetFormatsOf(info));
		}

		// As above, for the formats of the pass that needs it first instead of the
		// ones `info` states, so a pipeline made on demand is built once.
		TargetPipeline Create(const SDL_GPUGraphicsPipelineCreateInfo &info, TargetFormats formats);

		// One pipeline of several that are built together, see `CreateAll`.
		struct Wanted {
			// @param formats As for `Create`; none are the ones `info` states.
			Wanted(
				TargetPipeline &slot, const SDL_GPUGraphicsPipelineCreateInfo &info, TargetFormats formats = 0
			);

			TargetPipeline *Slot = nullptr;
			PipelineRecipe Recipe;
		};

		// `Create` for each of `wanted`, side by side on the job pool, for a frame that
		// brings several: it waits for the slowest instead of for all in turn.
		//
		// @param serial Whether this thread builds them alone, as a Metal device needs.
		// @return `false` when one was refused, whose slot is null, with `SDL_GetError` set.
		bool CreateAll(std::vector<Wanted> wanted, bool serial);

		// Keeps a pipeline that was built from `recipe` elsewhere.
		TargetPipeline Keep(SDL_GPUGraphicsPipeline *built, PipelineRecipe &&recipe);

		// Keeps a twin of a kept pipeline that was built from `PipelineRecipe::For` elsewhere.
		void KeepTwin(const TargetPipeline &pipeline, TargetFormats formats, SDL_GPUGraphicsPipeline *twin);

		// Releases a pipeline, its recipe and every twin, and leaves it null.
		void Release(TargetPipeline &pipeline);

		// Releases a shader once no kept recipe needs it.
		void ReleaseShader(SDL_GPUShader *shader);

		// The pipeline to bind in a pass with these formats.
		//
		// @return `pipeline` itself when it was built for them, else its twin. A
		//         twin the device refuses is logged once and answered by `pipeline`:
		//         installing a document builds the twins it needs and refuses it
		//         when one fails, so only a lost device ends here.
		SDL_GPUGraphicsPipeline *For(const TargetPipeline &pipeline, TargetFormats formats) {
			return pipeline.Formats == formats || pipeline.Handle == nullptr ? pipeline.Handle
																			 : Twin(pipeline.Handle, formats);
		}

		// Binds the pipeline `For` answers.
		void Bind(SDL_GPURenderPass *pass, const TargetPipeline &pipeline, TargetFormats formats) {
			SDL_BindGPUGraphicsPipeline(pass, For(pipeline, formats));
		}

		// The pipeline that draws a kept one's triangles as their edges, for a wireframe view.
		// Built the first time it is asked for, and released with the one it was made from.
		//
		// @return `pipeline` itself when the device refuses, which is logged once.
		TargetPipeline Lines(const TargetPipeline &pipeline);

		// Builds a pipeline's twin ahead of the first pass that needs it.
		//
		// @return `false` when the device refuses it. A null pipeline needs none.
		bool Warm(const TargetPipeline &pipeline, TargetFormats formats) {
			return pipeline.Formats == formats || pipeline.Handle == nullptr ||
				   Twin(pipeline.Handle, formats) != pipeline.Handle;
		}

		// `Warm` for every pipeline whose recipe was written for `formats`.
		bool WarmAll(TargetFormats formats, TargetFormats wanted);

		// Releases every pipeline, and every shader only a recipe still held.
		void Close();

	  private:
		struct Shader {
			uint32_t Recipes = 0;
			// Its owner is done with it and the last recipe releases it.
			bool Released = false;
		};

		SDL_GPUGraphicsPipeline *Twin(SDL_GPUGraphicsPipeline *pipeline, TargetFormats formats);
		void Drop(SDL_GPUGraphicsPipeline *pipeline, const PipelineRecipe &recipe);
		void DropShader(SDL_GPUShader *shader);

		SDL_GPUDevice *Device = nullptr;
		std::unordered_map<SDL_GPUGraphicsPipeline *, PipelineRecipe> Recipes;
		std::unordered_map<SDL_GPUShader *, Shader> Shaders;
	};
}
