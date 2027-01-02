#include "compute/ImageGraphFusion.hpp"
#include "compute/ImageGraphGpu.hpp"

namespace engine::render {
	bool RecordImageGraphNode(
		SDL_GPUCommandBuffer *command,
		SDL_GPUComputePipeline *pipeline,
		SDL_GPUSampler *sampler,
		const std::array<SDL_GPUTexture *, imagegraph::Limits::MaximumInputs> &inputs,
		SDL_GPUTexture *target,
		const ImageGraphGpuUniforms &uniforms,
		uint32_t stored,
		uint32_t firstRow,
		uint32_t rows
	) {
		SDL_GPUStorageTextureReadWriteBinding destination{};
		destination.texture = target;
		// The unified device queue orders earlier readers before this overwrite.
		// Cycling here would allocate new backing storage on every changed parameter.
		destination.cycle = false;
		SDL_GPUComputePass *pass = SDL_BeginGPUComputePass(command, &destination, 1, nullptr, 0);
		if (!pass) return false;
		SDL_BindGPUComputePipeline(pass, pipeline);
		std::array<SDL_GPUTextureSamplerBinding, imagegraph::Limits::MaximumInputs> bindings{};
		for (size_t index = 0; index < bindings.size(); ++index)
			bindings[index] = {inputs[index], sampler};
		SDL_BindGPUComputeSamplers(pass, 0, bindings.data(), static_cast<uint32_t>(bindings.size()));
		ImageGraphGpuUniforms band = uniforms;
		band.Control[0] |= stored << 8;
		band.Parameters[3] = static_cast<float>(firstRow);
		SDL_PushGPUComputeUniformData(command, 0, &band, sizeof(band));
		const uint32_t count = rows != 0 ? rows : static_cast<uint32_t>(uniforms.Extents[1]);
		SDL_DispatchGPUCompute(pass, (uniforms.Extents[0] + 7u) / 8u, (count + 7u) / 8u, 1);
		SDL_EndGPUComputePass(pass);
		return true;
	}

	bool RecordFusedImageGraphPass(
		SDL_GPUCommandBuffer *command,
		SDL_GPUComputePipeline *pipeline,
		SDL_GPUSampler *sampler,
		std::span<SDL_GPUTexture *const> reads,
		std::span<SDL_GPUTexture *const> writes,
		std::span<const std::array<uint32_t, 4>> numbers,
		const imagegraph::ImageExtent &extent
	) {
		std::array<SDL_GPUStorageTextureReadWriteBinding, ImageGraphFusionLimits::WRITES> targets{};
		std::array<SDL_GPUTextureSamplerBinding, ImageGraphFusionLimits::READS> bindings{};
		if (writes.size() > targets.size() || reads.size() > bindings.size()) return false;
		for (size_t index = 0; index < writes.size(); ++index)
			targets[index].texture = writes[index];
		for (size_t index = 0; index < reads.size(); ++index)
			bindings[index] = {reads[index], sampler};
		SDL_GPUComputePass *pass = SDL_BeginGPUComputePass(
			command, targets.data(), static_cast<uint32_t>(writes.size()), nullptr, 0
		);
		if (!pass) return false;
		SDL_BindGPUComputePipeline(pass, pipeline);
		if (!reads.empty())
			SDL_BindGPUComputeSamplers(pass, 0, bindings.data(), static_cast<uint32_t>(reads.size()));
		SDL_PushGPUComputeUniformData(
			command, 0, numbers.data(), static_cast<uint32_t>(numbers.size_bytes())
		);
		SDL_DispatchGPUCompute(pass, (extent.Width + 7) / 8, (extent.Height + 7) / 8, 1);
		SDL_EndGPUComputePass(pass);
		return true;
	}

	bool RecordImageGraphPublication(
		SDL_GPUCommandBuffer *command,
		SDL_GPUGraphicsPipeline *pipeline,
		SDL_GPUSampler *sampler,
		SDL_GPUTexture *source,
		SDL_GPUTexture *target,
		bool decode,
		PublicationSource region,
		bool cycle
	) {
		SDL_GPUColorTargetInfo attachment{};
		attachment.texture = target;
		attachment.cycle = cycle;
		attachment.load_op = SDL_GPU_LOADOP_DONT_CARE;
		attachment.store_op = SDL_GPU_STOREOP_STORE;
		SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(command, &attachment, 1, nullptr);
		if (!pass) return false;
		SDL_BindGPUGraphicsPipeline(pass, pipeline);
		const SDL_GPUTextureSamplerBinding binding{source, sampler};
		SDL_BindGPUFragmentSamplers(pass, 0, &binding, 1);
		const std::array<uint32_t, 4> controls{
			(decode ? 1u : 0u) | region.Stored << 8, region.Width, region.Height, region.Opaque ? 1u : 0u
		};
		SDL_PushGPUFragmentUniformData(command, 0, controls.data(), sizeof(controls));
		SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
		SDL_EndGPURenderPass(pass);
		return true;
	}
}
