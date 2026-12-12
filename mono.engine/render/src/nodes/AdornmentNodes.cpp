// The `adornments` node: every `SelectionBox`, handle and host line a view
// names, drawn in world space onto the finished display image.
//
// **After the tone map and any antialiasing, in place.** An adornment's colour
// is a display colour, so a pass before the tone map would change it and one
// before a temporal pass would leave it ghosting. Drawing onto the image it
// reads means a view with no adornments costs nothing: no copy, no pass.
//
// **The scene depth is sampled rather than attached**, because the display
// image may be an upscaled one and an attachment has to match its target's
// size. Nothing writes depth here.

#include "RendererAccess.hpp"
#include "capture/ViewRecording.hpp"
#include "diagnostics/GpuTransfers.hpp"
#include "interface/AdornmentBatch.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>

#include <glm/mat4x4.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace engine::render {
	namespace {
		// `adornment.vert`'s uniform block.
		struct AdornmentFrame {
			glm::mat4 ViewProjection;
			glm::vec4 Eye;
		};

		// `adornment.frag`'s.
		struct AdornmentPass {
			glm::vec4 Depth;
		};
	}

	// What adornments keep between frames: one resident buffer per view slot and
	// the pipelines.
	struct AdornmentResources {
		struct Slot {
			SDL_GPUBuffer *Buffer = nullptr;
			uint32_t Capacity = 0;
			uint32_t Count = 0;
			// The `AdornmentGeometry::Revision` the buffer holds.
			uint64_t Revision = 0;
		};

		SDL_GPUDevice *Device = nullptr;
		std::vector<Slot> Slots;
		SDL_GPUTransferBuffer *Transfer = nullptr;
		uint32_t TransferCapacity = 0;
		// One pipeline per target format the node has drawn onto.
		std::vector<std::pair<SDL_GPUTextureFormat, SDL_GPUGraphicsPipeline *>> Pipelines;
		std::vector<AdornmentRecord> Records;

		AdornmentResources() = default;
		AdornmentResources(const AdornmentResources &) = delete;
		AdornmentResources &operator=(const AdornmentResources &) = delete;
		~AdornmentResources() {
			if (Device == nullptr) return;
			for (Slot &slot : Slots)
				if (slot.Buffer != nullptr) gpu::ReleaseBuffer(Device, slot.Buffer);
			if (Transfer != nullptr) gpu::ReleaseTransferBuffer(Device, Transfer);
			for (auto &[format, pipeline] : Pipelines)
				if (pipeline != nullptr) SDL_ReleaseGPUGraphicsPipeline(Device, pipeline);
		}

		SDL_GPUGraphicsPipeline *PipelineFor(RendererAccess::Impl &state, SDL_GPUTextureFormat format) {
			for (const auto &[known, pipeline] : Pipelines)
				if (known == format) return pipeline;
			SDL_GPUGraphicsPipeline *pipeline = nullptr;
			SDL_GPUShader *vertex = state.LoadShader("adornment.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 1, 1);
			SDL_GPUShader *fragment = state.LoadShader("adornment.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 1);
			if (vertex != nullptr && fragment != nullptr) {
				SDL_GPUColorTargetDescription target{};
				target.format = format;
				target.blend_state.enable_blend = true;
				target.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
				target.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
				target.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
				target.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
				target.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
				target.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
				SDL_GPUGraphicsPipelineCreateInfo info{};
				info.vertex_shader = vertex;
				info.fragment_shader = fragment;
				info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
				info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
				info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
				info.rasterizer_state.enable_depth_clip = true;
				info.target_info.color_target_descriptions = &target;
				info.target_info.num_color_targets = 1;
				pipeline = SDL_CreateGPUGraphicsPipeline(state.Device, &info);
				if (pipeline == nullptr) ENGINE_ERROR("adornment pipeline: {}", SDL_GetError());
			}
			if (vertex != nullptr) SDL_ReleaseGPUShader(state.Device, vertex);
			if (fragment != nullptr) SDL_ReleaseGPUShader(state.Device, fragment);
			Pipelines.emplace_back(format, pipeline);
			return pipeline;
		}

		// Makes one slot's buffer hold `geometry`, uploading only when its
		// revision moved.
		// @return The bytes uploaded, or nothing when the device refused.
		std::optional<uint32_t>
		Upload(SDL_GPUCommandBuffer *command, Slot &slot, const AdornmentGeometry &geometry) {
			if (slot.Revision == geometry.Revision()) return 0;
			ENGINE_PROFILE_CAT("upload adornments", core::ProfileCategory::Render);
			const size_t dropped = PackAdornments(geometry.Lines(), geometry.Faces(), Records);
			core::Metrics::Count("render.adornments.dropped", dropped);
			const uint32_t bytes = static_cast<uint32_t>(Records.size() * sizeof(AdornmentRecord));
			if (bytes != 0) {
				// Doubling, so a selection that grows by one does not rebuild each time.
				const uint32_t capacity = std::bit_ceil(std::max(bytes, 4096u));
				if (slot.Capacity < bytes) {
					if (slot.Buffer != nullptr) gpu::ReleaseBuffer(Device, slot.Buffer);
					slot = {};
					SDL_GPUBufferCreateInfo info{};
					info.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
					info.size = capacity;
					slot.Buffer = gpu::CreateBuffer(Device, &info);
					if (slot.Buffer == nullptr) return std::nullopt;
					slot.Capacity = capacity;
				}
				if (TransferCapacity < bytes) {
					if (Transfer != nullptr) gpu::ReleaseTransferBuffer(Device, Transfer);
					TransferCapacity = 0;
					SDL_GPUTransferBufferCreateInfo info{};
					info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
					info.size = capacity;
					Transfer = gpu::CreateTransferBuffer(Device, &info);
					if (Transfer == nullptr) return std::nullopt;
					TransferCapacity = capacity;
				}
				// Cycled: an earlier view of this frame may still be copying out of it.
				void *mapped = SDL_MapGPUTransferBuffer(Device, Transfer, true);
				if (mapped == nullptr) return std::nullopt;
				std::memcpy(mapped, Records.data(), bytes);
				SDL_UnmapGPUTransferBuffer(Device, Transfer);
				SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
				if (copy == nullptr) return std::nullopt;
				const SDL_GPUTransferBufferLocation source{Transfer, 0};
				const SDL_GPUBufferRegion destination{slot.Buffer, 0, bytes};
				gpu::UploadBuffer(copy, &source, &destination, true, "adornments");
				SDL_EndGPUCopyPass(copy);
			}
			slot.Count = static_cast<uint32_t>(Records.size());
			slot.Revision = geometry.Revision();
			return bytes;
		}
	};

	bool ViewRecording::RecordNodeAdornments(const graph::RunContext &context) {
		const AdornmentGeometry *const geometry = Input.Source->Adornments;
		if (context.Reads.empty() || context.Writes.empty()) return false;
		const Impl::NamedTexture target = GraphTexture(context.Writes.front(), context, true);
		// The display image passes through, drawn on or not.
		Live.SnapshotNodeOutput = target.Texture;
		if (geometry == nullptr || geometry->Empty()) return true;
		if (!target.IsValid()) return false;

		if (!State->Adornments) {
			State->Adornments = std::make_shared<AdornmentResources>();
			State->Adornments->Device = State->Device;
		}
		AdornmentResources &resources = *State->Adornments;
		SDL_GPUGraphicsPipeline *const pipeline = resources.PipelineFor(*State, target.Format);
		SDL_GPUSampler *const sampler = State->OverlaySampler != nullptr ? State->OverlaySampler : Live.Sampler;
		if (pipeline == nullptr || sampler == nullptr) return true;
		if (resources.Slots.size() <= Input.TargetSlot) resources.Slots.resize(Input.TargetSlot + 1);
		AdornmentResources::Slot &slot = resources.Slots[Input.TargetSlot];

		EnterNamedPass(context.Name);
		const std::optional<uint32_t> uploaded = resources.Upload(Live.Command, slot, *geometry);
		if (!uploaded) {
			ENGINE_ERROR("adornments: upload failed: {}", SDL_GetError());
			return false;
		}
		Result.UploadedBytes += *uploaded;
		core::Metrics::Count("render.adornments.upload_bytes", *uploaded);
		if (slot.Count == 0) return true;

		const Impl::NamedTexture depth =
			context.Reads.size() > 1 ? GraphTexture(context.Reads[1], context, false) : Impl::NamedTexture{};
		const float width = static_cast<float>(target.Width);
		const float height = static_cast<float>(target.Height);
		const core::Vector3 eye = Input.CameraFrame.Position;
		const AdornmentFrame frame{
			Prepared.Matrices.ViewProjection,
			glm::vec4{eye.X, eye.Y, eye.Z, 2.0f / (height * std::abs(Prepared.Matrices.Projection[1][1]))},
		};
		AdornmentPass pass{glm::vec4{0.0f}};
		if (depth.IsValid())
			pass.Depth = glm::vec4{
				static_cast<float>(depth.Width) / width, static_cast<float>(depth.Height) / height, 1.0f, 0.0f
			};

		SDL_GPUColorTargetInfo colour{};
		colour.texture = target.Texture;
		colour.load_op = SDL_GPU_LOADOP_LOAD;
		colour.store_op = SDL_GPU_STOREOP_STORE;
		SDL_GPURenderPass *const opened = SDL_BeginGPURenderPass(Live.Command, &colour, 1, nullptr);
		if (opened == nullptr) return false;
		const SDL_GPUViewport viewport{0.0f, 0.0f, width, height, 0.0f, 1.0f};
		const SDL_Rect scissor{0, 0, static_cast<int>(target.Width), static_cast<int>(target.Height)};
		SDL_SetGPUViewport(opened, &viewport);
		SDL_SetGPUScissor(opened, &scissor);
		SDL_BindGPUGraphicsPipeline(opened, pipeline);
		SDL_BindGPUVertexStorageBuffers(opened, 0, &slot.Buffer, 1);
		const SDL_GPUTextureSamplerBinding binding{
			depth.IsValid() ? depth.Texture : State->FallbackTexture, sampler
		};
		SDL_BindGPUFragmentSamplers(opened, 0, &binding, 1);
		SDL_PushGPUVertexUniformData(Live.Command, 0, &frame, sizeof(frame));
		SDL_PushGPUFragmentUniformData(Live.Command, 0, &pass, sizeof(pass));
		SDL_DrawGPUPrimitives(opened, 6, slot.Count, 0, 0);
		SDL_EndGPURenderPass(opened);
		Result.DrawCalls++;
		core::Metrics::Count("render.adornments.records", slot.Count);
		return true;
	}
}
