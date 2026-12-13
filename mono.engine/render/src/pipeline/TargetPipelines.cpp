#include "pipeline/TargetPipelines.hpp"

#include "pipeline/RenderCounters.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>

#include <algorithm>

namespace engine::render {

	namespace {
		SDL_GPUTextureFormat FormatAt(TargetFormats formats, uint32_t index) {
			return static_cast<SDL_GPUTextureFormat>(
				formats >> (index * TARGET_FORMAT_BITS) & ((1u << TARGET_FORMAT_BITS) - 1)
			);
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

	TargetPipeline TargetPipelines::Create(const SDL_GPUGraphicsPipelineCreateInfo &info) {
		return Keep(SDL_CreateGPUGraphicsPipeline(Device, &info), info);
	}

	TargetPipeline
	TargetPipelines::Keep(SDL_GPUGraphicsPipeline *built, const SDL_GPUGraphicsPipelineCreateInfo &info) {
		if (built == nullptr) return {};
		Recipe &recipe = Recipes[built];
		recipe.Info = info;
		const auto &vertex = info.vertex_input_state;
		const auto &targets = info.target_info;
		if (vertex.num_vertex_buffers != 0)
			recipe.Buffers.assign(
				vertex.vertex_buffer_descriptions,
				vertex.vertex_buffer_descriptions + vertex.num_vertex_buffers
			);
		if (vertex.num_vertex_attributes != 0)
			recipe.Attributes.assign(
				vertex.vertex_attributes, vertex.vertex_attributes + vertex.num_vertex_attributes
			);
		if (targets.num_color_targets != 0)
			recipe.Targets.assign(
				targets.color_target_descriptions,
				targets.color_target_descriptions + targets.num_color_targets
			);
		recipe.Info.vertex_input_state.vertex_buffer_descriptions = recipe.Buffers.data();
		recipe.Info.vertex_input_state.vertex_attributes = recipe.Attributes.data();
		recipe.Info.target_info.color_target_descriptions = recipe.Targets.data();
		++Shaders[info.vertex_shader].Recipes;
		++Shaders[info.fragment_shader].Recipes;
		return {built, TargetFormatsOf(info)};
	}

	void TargetPipelines::Release(TargetPipeline &pipeline) {
		if (pipeline.Handle == nullptr) return;
		if (const auto found = Recipes.find(pipeline.Handle); found != Recipes.end()) {
			Drop(found->first, found->second);
			Recipes.erase(found);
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

	bool TargetPipelines::Holds(const TargetPipeline &pipeline, TargetFormats formats) const {
		if (pipeline.Formats == formats) return true;
		const auto found = Recipes.find(pipeline.Handle);
		return found != Recipes.end() && std::ranges::any_of(found->second.Twins, [&](const auto &twin) {
				   return twin.first == formats && twin.second != pipeline.Handle;
			   });
	}

	SDL_GPUGraphicsPipeline *TargetPipelines::Twin(SDL_GPUGraphicsPipeline *pipeline, TargetFormats formats) {
		const auto found = Recipes.find(pipeline);
		if (found == Recipes.end()) return pipeline;
		Recipe &recipe = found->second;
		for (const auto &[known, twin] : recipe.Twins)
			if (known == formats) return twin;

		ENGINE_PROFILE_CAT("renderer.create target pipeline", core::ProfileCategory::Render);
		std::vector<SDL_GPUColorTargetDescription> targets = recipe.Targets;
		for (uint32_t index = 0; index < targets.size(); ++index)
			targets[index].format = FormatAt(formats, index);
		SDL_GPUGraphicsPipelineCreateInfo info = recipe.Info;
		info.target_info.color_target_descriptions = targets.data();
		if (info.target_info.has_depth_stencil_target)
			info.target_info.depth_stencil_format = FormatAt(formats, MAXIMUM_TARGET_COLOURS);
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

	void TargetPipelines::Drop(SDL_GPUGraphicsPipeline *pipeline, const Recipe &recipe) {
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
