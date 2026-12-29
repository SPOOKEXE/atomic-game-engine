// The instance mask's pipelines, image and draws. See `InstanceMask.hpp`.

#include "InstanceMask.hpp"

#include "RenderTypes.hpp"
#include "SceneDepth.hpp"
#include "capture/ViewRecording.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/core/Log.hpp>

#include <glm/vec4.hpp>

#include <algorithm>
#include <memory>
#include <span>

namespace engine::render {

	InstanceMask::~InstanceMask() {
		for (const Sized &sized : Images)
			gpu::ReleaseTexture(Device, sized.Image);
	}

	void InstanceMask::Sort() {
		Starts.fill(0);
		for (const uint8_t mark : Marks)
			if (mark != 0) ++Starts[mark + size_t(1)];
		for (size_t mark = 1; mark < Starts.size(); ++mark)
			Starts[mark] += Starts[mark - 1];
		Slots.resize(Starts.back());
		std::array<uint32_t, 257> next = Starts;
		for (uint32_t slot = 0; slot < Marks.size(); ++slot)
			if (Marks[slot] != 0) Slots[next[Marks[slot]]++] = slot;
	}

	bool InstanceMask::Ensure(RendererAccess::Impl &state, uint32_t width, uint32_t height) {
		Device = state.Device;
		// From the opaque pipeline's vertex layout and depth format, with the shadow
		// vertex stages and an R8 target. Both faces are drawn and the depth is pulled
		// toward the eye a touch, so a surface passes the test against the depth the
		// opaque pass wrote for it.
		if (!PipelinesTried) {
			PipelinesTried = true;
			SDL_GPUShader *vertex = state.LoadShader("shadow.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 1, 6);
			SDL_GPUShader *packedVertex =
				state.LoadShader("packed-shadow.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 2, 5);
			SDL_GPUShader *fragment =
				state.LoadShader("instance-mask.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 2);
			if (vertex != nullptr && packedVertex != nullptr && fragment != nullptr) {
				SDL_GPUColorTargetDescription target{};
				target.format = SDL_GPU_TEXTUREFORMAT_R8_UNORM;
				SDL_GPUGraphicsPipelineCreateInfo info = state.VariantOpaqueInfo;
				info.fragment_shader = fragment;
				info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
				info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
				SceneDepth::PullNearer(info.rasterizer_state);
				info.depth_stencil_state.enable_depth_write = false;
				info.depth_stencil_state.compare_op = SceneDepth::NEARER_OR_SAME;
				info.target_info.color_target_descriptions = &target;
				info.target_info.num_color_targets = 1;
				for (size_t tested = 0; tested < Pipelines.size(); ++tested) {
					info.depth_stencil_state.enable_depth_test = tested != 0;
					info.vertex_shader = vertex;
					info.vertex_input_state = state.VariantOpaqueInfo.vertex_input_state;
					Pipelines[tested] = state.Graphics.Create(info);
					info.vertex_shader = packedVertex;
					info.vertex_input_state = SDL_GPUVertexInputState{};
					Packed[tested] = state.Graphics.Create(info);
					if (Pipelines[tested] == nullptr || Packed[tested] == nullptr)
						ENGINE_ERROR("instance mask pipeline: {}", SDL_GetError());
				}
			}
			state.Graphics.ReleaseShader(vertex);
			state.Graphics.ReleaseShader(packedVertex);
			state.Graphics.ReleaseShader(fragment);
			state.InstanceMaskPipelines = Pipelines;
			state.PackedInstanceMaskPipelines = Packed;
		}
		for (size_t tested = 0; tested < Pipelines.size(); ++tested)
			if (Pipelines[tested] == nullptr || Packed[tested] == nullptr) return false;

		Image = nullptr;
		for (Sized &sized : Images)
			if (sized.Width == width && sized.Height == height) {
				sized.Used = ++Uses;
				Image = sized.Image;
				return true;
			}
		if (Images.size() >= MAXIMUM_SIZES) {
			const auto oldest = std::ranges::min_element(Images, {}, &Sized::Used);
			gpu::ReleaseTexture(Device, oldest->Image);
			Images.erase(oldest);
		}
		SDL_GPUTextureCreateInfo info{};
		info.type = SDL_GPU_TEXTURETYPE_2D;
		info.format = SDL_GPU_TEXTUREFORMAT_R8_UNORM;
		info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
		info.width = width;
		info.height = height;
		info.layer_count_or_depth = 1;
		info.num_levels = 1;
		Image = gpu::CreateTexture(Device, &info);
		if (Image == nullptr) {
			ENGINE_ERROR("instance mask: could not allocate {}x{}", width, height);
			return false;
		}
		Images.push_back({Image, width, height, ++Uses});
		return true;
	}

	MaskedPicture ViewRecording::MaskedView(const Impl::NamedTexture &depth) const {
		return {
			.Depth = depth,
			.Area = {0, 0, static_cast<int>(Prepared.SceneWidth), static_cast<int>(Prepared.SceneHeight)},
			.ViewProjection = Prepared.Matrices.ViewProjection
		};
	}

	InstanceMask *ViewRecording::PrepareInstanceMask(uint32_t width, uint32_t height) {
		if (!State->RowMask) State->RowMask = std::make_shared<InstanceMask>();
		InstanceMask &mask = *State->RowMask;
		if (!mask.Ensure(*State, width, height)) return nullptr;
		mask.Marks.assign(State->SlotMesh.size(), 0);
		return &mask;
	}

	SDL_GPURenderPass *ViewRecording::BeginInstanceMask(InstanceMask &mask, const MaskedPicture &picture) {
		mask.Sort();
		SDL_GPUColorTargetInfo image{};
		image.texture = mask.Image;
		image.load_op = SDL_GPU_LOADOP_CLEAR;
		image.store_op = SDL_GPU_STOREOP_STORE;
		image.clear_color = SDL_FColor{0.0f, 0.0f, 0.0f, 0.0f};
		SDL_GPUDepthStencilTargetInfo scene{};
		scene.texture = picture.Depth.Texture;
		scene.load_op = SDL_GPU_LOADOP_LOAD;
		scene.store_op = SDL_GPU_STOREOP_STORE;
		scene.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
		scene.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
		SDL_GPURenderPass *const pass = SDL_BeginGPURenderPass(Live.Command, &image, 1, &scene);
		if (pass == nullptr) return nullptr;
		const SDL_GPUViewport viewport{
			static_cast<float>(picture.Area.x),
			static_cast<float>(picture.Area.y),
			static_cast<float>(picture.Area.w),
			static_cast<float>(picture.Area.h),
			0.0f,
			1.0f
		};
		SDL_SetGPUViewport(pass, &viewport);
		SDL_SetGPUScissor(pass, &picture.Area);
		const auto casters = ShadowCasterUniforms::OfScene(picture.ViewProjection);
		SDL_PushGPUVertexUniformData(Live.Command, 0, &casters, sizeof(casters));
		return pass;
	}

	void ViewRecording::DrawInstanceMask(
		SDL_GPURenderPass *pass, InstanceMask &mask, const MaskedPicture &picture, bool tested, uint8_t mark
	) {
		const std::span slots =
			std::span(mask.Slots)
				.subspan(mask.Starts[mark], mask.Starts[mark + size_t(1)] - mask.Starts[mark]);
		if (slots.empty()) return;
		State->BindPipeline(
			pass,
			mask.Pipelines[tested ? 1 : 0],
			Impl::PipelineFamily::Other,
			PackTargetFormats(SDL_GPU_TEXTUREFORMAT_R8_UNORM, picture.Depth.Format)
		);
		State->BindInstanceBuffers(pass);
		const SDL_GPUBufferBinding indexBinding{State->Meshes.Indices(), 0};
		SDL_BindGPUIndexBuffer(pass, &indexBinding, SDL_GPU_INDEXELEMENTSIZE_32BIT);
		const glm::vec4 value{static_cast<float>(mark) / 255.0f, picture.Whole ? 1.0f : 0.0f, 0.0f, 0.0f};
		SDL_PushGPUFragmentUniformData(Live.Command, 1, &value, sizeof(value));
		const auto draw = [&](uint32_t first, uint32_t count) {
			Result.DrawCalls += State->DrawSlots(
				Live.Command,
				pass,
				first,
				count,
				nullptr,
				nullptr,
				nullptr,
				nullptr,
				nullptr,
				picture.TagFilter,
				Result.Triangles,
				nullptr,
				Impl::SlotSelection::All,
				Impl::VisibilityPass::Secondary,
				Prepared.Pipeline->Name
			);
		};
		// A mark is mostly one part or a few neighbours, and there may be a mark for each of
		// hundreds of parts, so a walk over all slots for each would be most of the work.
		constexpr size_t PLACES = 8;
		size_t places = 1;
		for (size_t at = 1; at < slots.size() && places <= PLACES; ++at)
			places += slots[at] != slots[at - 1] + 1;
		if (places <= PLACES) {
			for (size_t at = 0; at < slots.size();) {
				size_t end = at + 1;
				while (end < slots.size() && slots[end] == slots[end - 1] + 1)
					++end;
				draw(slots[at], static_cast<uint32_t>(end - at));
				at = end;
			}
			return;
		}
		mask.Selected.assign(mask.Marks.size(), 0);
		for (const uint32_t slot : slots)
			mask.Selected[slot] = 1;
		State->SecondarySlotMask = mask.Selected;
		draw(slots.front(), slots.back() + 1 - slots.front());
		State->SecondarySlotMask = {};
	}
}
