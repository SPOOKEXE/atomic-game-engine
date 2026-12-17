#include "resources/TextureDraw.hpp"

#include "RendererAccess.hpp"
#include "RendererState.hpp"

namespace engine::render {
	SDL_GPUGraphicsPipeline *Renderer::Impl::CreateImagePipeline(
		const char *fragmentName, uint32_t samplers, uint32_t uniformBuffers, SDL_GPUTextureFormat format
	) {
		SDL_GPUShader *vertex = LoadShader("overlay.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 0);
		SDL_GPUShader *fragment =
			LoadShader(fragmentName, SDL_GPU_SHADERSTAGE_FRAGMENT, samplers, uniformBuffers);
		SDL_GPUGraphicsPipeline *created = nullptr;
		if (vertex && fragment) {
			SDL_GPUColorTargetDescription target{};
			target.format = format;
			SDL_GPUGraphicsPipelineCreateInfo pipeline{};
			pipeline.vertex_shader = vertex;
			pipeline.fragment_shader = fragment;
			pipeline.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
			pipeline.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
			pipeline.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
			pipeline.target_info.color_target_descriptions = &target;
			pipeline.target_info.num_color_targets = 1;
			created = SDL_CreateGPUGraphicsPipeline(Device, &pipeline);
		}
		if (vertex) SDL_ReleaseGPUShader(Device, vertex);
		if (fragment) SDL_ReleaseGPUShader(Device, fragment);
		return created;
	}

	bool Renderer::Impl::DrawTexture(
		SDL_GPUCommandBuffer *command, SDL_GPUTexture *source, const TextureDrawTarget &target
	) {
		SDL_GPUGraphicsPipeline *&pipeline = TextureDrawPipelines[target.Format];
		if (!pipeline) pipeline = CreateImagePipeline("texture-copy.frag", 1, 0, target.Format);
		if (!pipeline) return false;
		SDL_GPUColorTargetInfo attachment{};
		attachment.texture = target.Texture;
		attachment.layer_or_depth_plane = target.Layer;
		attachment.load_op = SDL_GPU_LOADOP_LOAD;
		attachment.store_op = SDL_GPU_STOREOP_STORE;
		SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(command, &attachment, 1, nullptr);
		if (!pass) return false;
		const SDL_GPUViewport viewport{
			0, 0, static_cast<float>(target.Width), static_cast<float>(target.Height), 0, 1
		};
		SDL_SetGPUViewport(pass, &viewport);
		SDL_BindGPUGraphicsPipeline(pass, pipeline);
		const SDL_GPUTextureSamplerBinding binding{source, Textures.Sampler()};
		SDL_BindGPUFragmentSamplers(pass, 0, &binding, 1);
		SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
		SDL_EndGPURenderPass(pass);
		return true;
	}

	bool DrawTexture(
		Renderer &renderer,
		SDL_GPUCommandBuffer *command,
		SDL_GPUTexture *source,
		const TextureDrawTarget &target
	) {
		return RendererAccess::State(renderer)->DrawTexture(command, source, target);
	}
}
