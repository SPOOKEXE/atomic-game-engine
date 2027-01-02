#include "resources/BuiltInShaders.hpp"
#include "resources/DeviceShaders.hpp"
#include "resources/ShaderBinary.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/render/interface/PanelImages.hpp>

#include <SDL3/SDL.h>

#include <iterator>
#include <string_view>
#include <vector>

namespace engine::render {
	namespace {
		SDL_GPUShader *
		LoadPanelShader(SDL_GPUDevice *device, std::string_view name, SDL_GPUShaderStage stage) {
			const ShaderBinary binary = ShaderBinaryFor(device);
			const std::vector<uint8_t> code = BuiltInShaderCode(name);
			if (code.empty()) return nullptr;
			SDL_GPUShaderCreateInfo info{};
			info.code = code.data();
			info.code_size = code.size();
			info.entrypoint = binary.EntryPoint;
			info.format = binary.Format;
			info.stage = stage;
			info.num_samplers = stage == SDL_GPU_SHADERSTAGE_FRAGMENT ? 1 : 0;
			info.num_uniform_buffers = stage == SDL_GPU_SHADERSTAGE_VERTEX ? 1 : 0;
			return CreateDeviceShader(device, info);
		}
	}

	void *CreatePanelImagePipeline(const BackendHandles &backend) {
		ENGINE_PROFILE_CAT("panel image pipeline", core::ProfileCategory::Interface);
		auto *const device = static_cast<SDL_GPUDevice *>(backend.Device);
		if (device == nullptr) return nullptr;
		SDL_GPUShader *const vertex = LoadPanelShader(device, "panel-image.vert", SDL_GPU_SHADERSTAGE_VERTEX);
		SDL_GPUShader *const fragment =
			LoadPanelShader(device, "panel-image.frag", SDL_GPU_SHADERSTAGE_FRAGMENT);

		SDL_GPUVertexBufferDescription buffer{};
		buffer.pitch = 20;
		buffer.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
		const SDL_GPUVertexAttribute attributes[]{
			{0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, 0},
			{1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, 8},
			{2, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM, 16},
		};
		SDL_GPUColorTargetDescription target{};
		target.format = static_cast<SDL_GPUTextureFormat>(backend.ColourFormat);
		target.blend_state.enable_blend = true;
		target.blend_state.color_blend_op = target.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
		target.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
		target.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
		target.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
		target.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;

		SDL_GPUGraphicsPipelineCreateInfo info{};
		info.vertex_shader = vertex;
		info.fragment_shader = fragment;
		info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
		info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
		info.vertex_input_state.vertex_buffer_descriptions = &buffer;
		info.vertex_input_state.num_vertex_buffers = 1;
		info.vertex_input_state.vertex_attributes = attributes;
		info.vertex_input_state.num_vertex_attributes = std::size(attributes);
		info.target_info.color_target_descriptions = &target;
		info.target_info.num_color_targets = 1;
		SDL_GPUGraphicsPipeline *const pipeline =
			vertex != nullptr && fragment != nullptr ? SDL_CreateGPUGraphicsPipeline(device, &info) : nullptr;
		if (pipeline == nullptr) ENGINE_ERROR("panel images: pipeline: {}", SDL_GetError());
		for (SDL_GPUShader *const shader : {vertex, fragment})
			if (shader != nullptr) SDL_ReleaseGPUShader(device, shader);
		return pipeline;
	}

	void ReleasePanelImagePipeline(const BackendHandles &backend, void *pipeline) {
		if (backend.Device != nullptr && pipeline != nullptr)
			SDL_ReleaseGPUGraphicsPipeline(
				static_cast<SDL_GPUDevice *>(backend.Device), static_cast<SDL_GPUGraphicsPipeline *>(pipeline)
			);
	}
}
