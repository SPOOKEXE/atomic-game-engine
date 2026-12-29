#include "pipeline/TargetPipelines.hpp"

#include "pipeline/RenderCounters.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/parallel/Jobs.hpp>

#include <algorithm>
#include <array>
#include <string>
#include <utility>

namespace engine::render {

	namespace {
		SDL_GPUTextureFormat FormatAt(TargetFormats formats, uint32_t index) {
			return static_cast<SDL_GPUTextureFormat>(
				formats >> (index * TARGET_FORMAT_BITS) & ((1u << TARGET_FORMAT_BITS) - 1)
			);
		}

		// `info` with other attachment formats. `targets` holds the colours it
		// points at and has to outlive it.
		SDL_GPUGraphicsPipelineCreateInfo Retarget(
			const SDL_GPUGraphicsPipelineCreateInfo &info,
			TargetFormats formats,
			std::span<SDL_GPUColorTargetDescription, MAXIMUM_TARGET_COLOURS> targets
		) {
			SDL_GPUGraphicsPipelineCreateInfo changed = info;
			const uint32_t colours = info.target_info.num_color_targets;
			std::copy_n(info.target_info.color_target_descriptions, colours, targets.begin());
			for (uint32_t index = 0; index < colours; ++index)
				targets[index].format = FormatAt(formats, index);
			changed.target_info.color_target_descriptions = targets.data();
			if (info.target_info.has_depth_stencil_target)
				changed.target_info.depth_stencil_format = FormatAt(formats, MAXIMUM_TARGET_COLOURS);
			return changed;
		}
	}

	TargetFormats TargetFormatsOf(const SDL_GPUGraphicsPipelineCreateInfo &info) {
		TargetFormats formats = PackTargetFormats(
			std::span<const SDL_GPUTextureFormat>{},
			info.target_info.has_depth_stencil_target ? info.target_info.depth_stencil_format
													  : SDL_GPU_TEXTUREFORMAT_INVALID
		);
		for (uint32_t index = 0; index < info.target_info.num_color_targets; ++index)
			formats |= static_cast<TargetFormats>(info.target_info.color_target_descriptions[index].format)
					   << (index * TARGET_FORMAT_BITS);
		return formats;
	}

	TargetPipeline
	TargetPipelines::Create(const SDL_GPUGraphicsPipelineCreateInfo &info, TargetFormats formats) {
		std::array<SDL_GPUColorTargetDescription, MAXIMUM_TARGET_COLOURS> targets;
		PipelineRecipe recipe(Retarget(info, formats, targets));
		SDL_GPUGraphicsPipeline *const built = SDL_CreateGPUGraphicsPipeline(Device, &recipe.Info);
		return Keep(built, std::move(recipe));
	}

	TargetPipelines::Wanted::Wanted(
		TargetPipeline &slot, const SDL_GPUGraphicsPipelineCreateInfo &info, TargetFormats formats
	)
		: Slot(&slot) {
		std::array<SDL_GPUColorTargetDescription, MAXIMUM_TARGET_COLOURS> targets;
		Recipe = PipelineRecipe(Retarget(info, formats != 0 ? formats : TargetFormatsOf(info), targets));
	}

	bool TargetPipelines::CreateAll(std::vector<Wanted> wanted, bool serial) {
		std::vector<SDL_GPUGraphicsPipeline *> built(wanted.size());
		// SDL's error string is per thread.
		std::vector<std::string> errors(wanted.size());
		parallel::Jobs::For(
			serial ? parallel::JobContext::Serial : parallel::JobContext::Threaded,
			wanted.size(),
			1,
			[&](size_t first, size_t last) {
				for (size_t index = first; index < last; ++index) {
					built[index] = SDL_CreateGPUGraphicsPipeline(Device, &wanted[index].Recipe.Info);
					if (built[index] == nullptr) errors[index] = SDL_GetError();
				}
			},
			2
		);
		bool all = true;
		for (size_t index = 0; index < wanted.size(); ++index) {
			*wanted[index].Slot = Keep(built[index], std::move(wanted[index].Recipe));
			if (built[index] == nullptr && std::exchange(all, false))
				SDL_SetError("%s", errors[index].c_str());
		}
		return all;
	}

	PipelineRecipe::PipelineRecipe(const SDL_GPUGraphicsPipelineCreateInfo &info) : Info(info) {
		const auto &vertex = info.vertex_input_state;
		const auto &targets = info.target_info;
		if (vertex.num_vertex_buffers != 0)
			Buffers.assign(
				vertex.vertex_buffer_descriptions,
				vertex.vertex_buffer_descriptions + vertex.num_vertex_buffers
			);
		if (vertex.num_vertex_attributes != 0)
			Attributes.assign(
				vertex.vertex_attributes, vertex.vertex_attributes + vertex.num_vertex_attributes
			);
		if (targets.num_color_targets != 0)
			Targets.assign(
				targets.color_target_descriptions,
				targets.color_target_descriptions + targets.num_color_targets
			);
		Info.vertex_input_state.vertex_buffer_descriptions = Buffers.data();
		Info.vertex_input_state.vertex_attributes = Attributes.data();
		Info.target_info.color_target_descriptions = Targets.data();
	}

	PipelineRecipe PipelineRecipe::For(TargetFormats formats) const {
		std::array<SDL_GPUColorTargetDescription, MAXIMUM_TARGET_COLOURS> targets;
		return PipelineRecipe(Retarget(Info, formats, targets));
	}

	TargetPipeline TargetPipelines::Keep(SDL_GPUGraphicsPipeline *built, PipelineRecipe &&recipe) {
		if (built == nullptr) return {};
		++Shaders[recipe.Info.vertex_shader].Recipes;
		++Shaders[recipe.Info.fragment_shader].Recipes;
		const TargetFormats formats = TargetFormatsOf(recipe.Info);
		Recipes[built] = std::move(recipe);
		return {built, formats};
	}

	void TargetPipelines::KeepTwin(
		const TargetPipeline &pipeline, TargetFormats formats, SDL_GPUGraphicsPipeline *twin
	) {
		Recipes.at(pipeline.Handle).Twins.emplace_back(formats, twin);
		Count(RenderCounter::PipelineTargetCreates, 1);
	}

	void TargetPipelines::Release(TargetPipeline &pipeline) {
		if (pipeline.Handle == nullptr) return;
		if (const auto found = Recipes.find(pipeline.Handle); found != Recipes.end()) {
			Drop(found->first, found->second);
			TargetPipeline edges = found->second.Edges;
			Recipes.erase(found);
			if (edges.Handle != pipeline.Handle) Release(edges);
		}
		pipeline = {};
	}

	void TargetPipelines::ReleaseShader(SDL_GPUShader *shader) {
		if (shader == nullptr) return;
		if (const auto found = Shaders.find(shader); found != Shaders.end())
			found->second.Released = true;
		else
			SDL_ReleaseGPUShader(Device, shader);
	}

	bool TargetPipelines::WarmAll(TargetFormats formats, TargetFormats wanted) {
		if (formats == wanted) return true;
		bool warmed = true;
		for (const auto &[pipeline, recipe] : Recipes)
			if (TargetFormatsOf(recipe.Info) == formats) warmed &= Warm({pipeline, formats}, wanted);
		return warmed;
	}

	SDL_GPUGraphicsPipeline *TargetPipelines::Twin(SDL_GPUGraphicsPipeline *pipeline, TargetFormats formats) {
		const auto found = Recipes.find(pipeline);
		if (found == Recipes.end()) return pipeline;
		PipelineRecipe &recipe = found->second;
		for (const auto &[known, twin] : recipe.Twins)
			if (known == formats) return twin;

		ENGINE_PROFILE_CAT("renderer.create target pipeline", core::ProfileCategory::Render);
		std::array<SDL_GPUColorTargetDescription, MAXIMUM_TARGET_COLOURS> targets;
		const SDL_GPUGraphicsPipelineCreateInfo info = Retarget(recipe.Info, formats, targets);
		SDL_GPUGraphicsPipeline *twin = SDL_CreateGPUGraphicsPipeline(Device, &info);
		if (twin == nullptr) {
			ENGINE_ERROR("pipeline for target formats {:#x}: {}", formats, SDL_GetError());
			twin = pipeline;
		} else {
			Count(RenderCounter::PipelineTargetCreates, 1);
		}
		recipe.Twins.emplace_back(formats, twin);
		return twin;
	}

	TargetPipeline TargetPipelines::Lines(const TargetPipeline &pipeline) {
		const auto found = Recipes.find(pipeline.Handle);
		if (found == Recipes.end()) return pipeline;
		TargetPipeline &edges = found->second.Edges;
		if (edges.Handle != nullptr) return edges;

		ENGINE_PROFILE_CAT("renderer.create line pipeline", core::ProfileCategory::Render);
		PipelineRecipe recipe = found->second.For(pipeline.Formats);
		recipe.Info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_LINE;
		SDL_GPUGraphicsPipeline *const built = SDL_CreateGPUGraphicsPipeline(Device, &recipe.Info);
		if (built == nullptr) {
			ENGINE_ERROR("pipeline for a wireframe view: {}", SDL_GetError());
			return edges = pipeline;
		}
		return edges = Keep(built, std::move(recipe));
	}

	void TargetPipelines::Drop(SDL_GPUGraphicsPipeline *pipeline, const PipelineRecipe &recipe) {
		for (const auto &[formats, twin] : recipe.Twins)
			if (twin != pipeline) SDL_ReleaseGPUGraphicsPipeline(Device, twin);
		SDL_ReleaseGPUGraphicsPipeline(Device, pipeline);
		DropShader(recipe.Info.vertex_shader);
		DropShader(recipe.Info.fragment_shader);
	}

	void TargetPipelines::DropShader(SDL_GPUShader *shader) {
		const auto found = Shaders.find(shader);
		if (found == Shaders.end() || --found->second.Recipes != 0) return;
		const bool released = found->second.Released;
		Shaders.erase(found);
		if (released) SDL_ReleaseGPUShader(Device, shader);
	}

	void TargetPipelines::Close() {
		for (auto &[pipeline, recipe] : Recipes)
			Drop(pipeline, recipe);
		Recipes.clear();
		Shaders.clear();
		Device = nullptr;
	}
}
