#include "raytrace/SurfaceMeans.hpp"

#include "RendererState.hpp"
#include "SceneDepth.hpp"
#include "diagnostics/GpuTransfers.hpp"
#include "diagnostics/SubmissionTimings.hpp"
#include "impostor/ImpostorLibrary.hpp"
#include "pipeline/ImageFormats.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/core/types/Color3.hpp>
#include <engine/graph/Cull.hpp>

#include <algorithm>
#include <utility>

namespace engine::render {
	namespace {
		constexpr uint32_t MEANS_WIDE = SurfaceMeans::SIDES * SurfaceMeans::SIDE_PIXELS;
		constexpr uint32_t MEANS_HIGH = SurfaceMeans::BATCH * SurfaceMeans::SIDE_PIXELS;
		constexpr uint32_t MEANS_BYTES = MEANS_WIDE * MEANS_HIGH * 4;
		constexpr std::array<SDL_GPUTextureFormat, 8> MEANS_FORMATS = GBufferTargets(ViewImageFormats{});
		constexpr SDL_GPUTextureFormat MEANS_DEPTH = ViewImageFormats{}.Depth;
		static_assert(MEANS_FORMATS[0] == SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB);
		// Triangles a batch draws before it takes no more subjects.
		constexpr uint64_t MEANS_TRIANGLES = 500'000;
		// Answers kept before they are all forgotten, which costs a few batches.
		constexpr size_t MOST_ANSWERS = 4096;
	}

	const SurfaceMeans::Answer *SurfaceMeans::Find(uint64_t key) const {
		const auto found = Answers.find(key);
		return found == Answers.end() ? nullptr : &found->second;
	}

	std::optional<glm::vec3> SurfaceMeans::Like(uint64_t kind) const {
		const auto found = Latest.find(kind);
		return found == Latest.end() ? std::nullopt : std::optional(found->second);
	}

	bool SurfaceMeans::Load(RendererAccess::Impl &state) {
		if (Readback != nullptr) return true;
		const auto image = [&](SDL_GPUTextureFormat format, SDL_GPUTextureUsageFlags usage) {
			SDL_GPUTextureCreateInfo info{};
			info.type = SDL_GPU_TEXTURETYPE_2D;
			info.format = format;
			info.usage = usage;
			info.width = MEANS_WIDE;
			info.height = MEANS_HIGH;
			info.layer_count_or_depth = 1;
			info.num_levels = 1;
			return gpu::CreateTexture(state.Device, &info);
		};
		bool made = true;
		for (size_t target = 0; target < Images.size(); ++target) {
			Images[target] = image(MEANS_FORMATS[target], SDL_GPU_TEXTUREUSAGE_COLOR_TARGET);
			made = made && Images[target] != nullptr;
		}
		Depth = image(MEANS_DEPTH, SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET);
		SDL_GPUTransferBufferCreateInfo info{};
		info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
		info.size = MEANS_BYTES;
		if (made && Depth != nullptr) Readback = gpu::CreateTransferBuffer(state.Device, &info);
		if (Readback != nullptr) return true;
		ENGINE_WARN_EVERY(10.0, "traced light: no room to average surface shaders: {}", SDL_GetError());
		Release(state.Device);
		return false;
	}

	void SurfaceMeans::Draw(
		RendererAccess::Impl &state, SDL_GPUCommandBuffer *command, std::span<const Subject> wanted
	) {
		// A wireframe is not the surface.
		if (!Free() || wanted.empty() || state.WireframeMode || state.GBufferPipeline == nullptr ||
			state.ActiveInstanceWorld == nullptr || !Load(state))
			return;
		ENGINE_PROFILE_CAT("average surface shaders", core::ProfileCategory::Render);
		std::array<SDL_GPUColorTargetInfo, 8> targets{};
		for (size_t target = 0; target < targets.size(); ++target) {
			targets[target].texture = Images[target];
			targets[target].load_op = SDL_GPU_LOADOP_CLEAR;
			targets[target].store_op = target == 0 ? SDL_GPU_STOREOP_STORE : SDL_GPU_STOREOP_DONT_CARE;
			targets[target].cycle = true;
		}
		SDL_GPUDepthStencilTargetInfo depth{};
		depth.texture = Depth;
		depth.clear_depth = SceneDepth::EMPTY;
		depth.load_op = SDL_GPU_LOADOP_CLEAR;
		depth.store_op = SDL_GPU_STOREOP_DONT_CARE;
		depth.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
		depth.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
		depth.cycle = true;
		SDL_GPURenderPass *const pass =
			SDL_BeginGPURenderPass(command, targets.data(), Uint32(targets.size()), &depth);
		if (pass == nullptr) return;
		state.BindPipeline(
			pass,
			state.GBufferPipeline,
			RendererAccess::Impl::PipelineFamily::GBuffer,
			PackTargetFormats(MEANS_FORMATS, MEANS_DEPTH)
		);
		state.BindInstanceBuffers(pass);
		const SDL_GPUBufferBinding indices{state.Meshes.Indices(), 0};
		SDL_BindGPUIndexBuffer(pass, &indices, SDL_GPU_INDEXELEMENTSIZE_32BIT);
		const LightUniforms lights{};
		SDL_PushGPUFragmentUniformData(command, 1, &lights, sizeof(lights));
		const BeamUniforms beams{};
		SDL_PushGPUFragmentUniformData(command, 2, &beams, sizeof(beams));

		Asked.clear();
		Areas = {};
		uint64_t triangles = 0;
		for (const Subject &subject : wanted) {
			if (Asked.size() == BATCH || triangles >= MEANS_TRIANGLES) break;
			const size_t place = Asked.size();
			Asked.push_back(subject);
			if (subject.Row >= state.SceneSlotOfSource.size() || subject.Row >= state.SceneInstances.size())
				continue;
			const uint32_t slot = state.SceneSlotOfSource[subject.Row];
			if (slot >= state.SlotLod.size()) continue;
			const auto variant = state.ShaderVariants.find(
				RendererAccess::Impl::ShaderVariantKey(state.SlotShader[slot], state.SlotShaderOwner[slot])
			);
			// A whole program of its own shades itself and has no colour to give.
			if (variant == state.ShaderVariants.end() || variant->second.GBuffer == nullptr) continue;
			const core::AABB bounds = graph::BoundsOf(state.SceneInstances[subject.Row]);
			const core::Vector3 centre = bounds.Centre(), size = bounds.Size();
			const ImpostorBox box{
				{centre.X, centre.Y, centre.Z},
				glm::max(glm::vec3(size.X, size.Y, size.Z) * 0.5f, glm::vec3(1e-4f)),
			};
			const LightingUniforms lighting{};
			// The finest mesh, whatever level the camera would choose for the row.
			const uint32_t level = std::exchange(state.SlotLod[slot], NO_LOD_DRAW);
			for (uint32_t side = 0; side < SIDES; ++side) {
				const int along = int(side / 2), right = (along + 1) % 3, up = (along + 2) % 3;
				ImpostorAxes axes{glm::vec3(0.0f), glm::vec3(0.0f), glm::vec3(0.0f)};
				axes.Direction[along] = side % 2 == 0 ? 1.0f : -1.0f;
				axes.Right[right] = axes.Direction[along];
				axes.Up[up] = 1.0f;
				const SDL_GPUViewport viewport{
					float(side * SIDE_PIXELS),
					float(place * SIDE_PIXELS),
					float(SIDE_PIXELS),
					float(SIDE_PIXELS),
					0.0f,
					1.0f
				};
				const SDL_Rect scissor{
					int(side * SIDE_PIXELS), int(place * SIDE_PIXELS), int(SIDE_PIXELS), int(SIDE_PIXELS)
				};
				SDL_SetGPUViewport(pass, &viewport);
				SDL_SetGPUScissor(pass, &scissor);
				const auto frame = FrameUniforms::OfScene(ImpostorClip(box, axes));
				SDL_PushGPUVertexUniformData(command, 0, &frame, sizeof(frame));
				state.DrawSlots(
					command, pass, slot, 1, &lighting, nullptr, nullptr, nullptr, nullptr, 0, triangles
				);
				Areas[place][side] = 4.0f * box.Half[right] * box.Half[up];
			}
			state.SlotLod[slot] = level;
		}
		SDL_EndGPURenderPass(pass);
		state.ActivePipeline = {};
		Stage = Phase::Drawn;
		DrawnAt = state.FrameCounter;
	}

	void SurfaceMeans::Collect(RendererAccess::Impl &state) {
		if (Stage == Phase::Drawn && DrawnAt != state.FrameCounter) {
			// The drawing went to the device with an earlier frame, so a command of its
			// own reads what that one drew.
			SDL_GPUCommandBuffer *const command = SDL_AcquireGPUCommandBuffer(state.Device);
			if (command == nullptr) return;
			SubmissionRange timing(state.Device, command, "gpu surface average readback");
			SDL_GPUCopyPass *const copy = SDL_BeginGPUCopyPass(command);
			SDL_GPUTextureRegion region{};
			region.texture = Images[0];
			region.w = MEANS_WIDE;
			region.h = MEANS_HIGH;
			region.d = 1;
			SDL_GPUTextureTransferInfo into{};
			into.transfer_buffer = Readback;
			gpu::DownloadTexture(copy, &region, &into, MEANS_BYTES, "surface shader average");
			SDL_EndGPUCopyPass(copy);
			timing.End();
			Fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
			Stage = Fence != nullptr ? Phase::Copying : Phase::Free;
			return;
		}
		if (Stage != Phase::Copying || !SDL_QueryGPUFence(state.Device, Fence)) return;
		SDL_ReleaseGPUFence(state.Device, std::exchange(Fence, nullptr));
		Stage = Phase::Free;
		const auto *const pixels =
			static_cast<const uint8_t *>(SDL_MapGPUTransferBuffer(state.Device, Readback, false));
		if (pixels == nullptr) return;
		if (Answers.size() > MOST_ANSWERS) {
			Answers.clear();
			Latest.clear();
		}
		for (size_t place = 0; place < Asked.size(); ++place) {
			glm::vec3 sum(0.0f);
			float seen = 0.0f;
			for (uint32_t side = 0; side < SIDES; ++side)
				for (uint32_t pixel = 0; pixel < SIDE_PIXELS * SIDE_PIXELS; ++pixel) {
					const size_t row = place * SIDE_PIXELS + pixel / SIDE_PIXELS;
					const size_t column = size_t(side) * SIDE_PIXELS + pixel % SIDE_PIXELS;
					const uint8_t *const at = pixels + (row * MEANS_WIDE + column) * 4;
					if (at[3] == 0) continue;
					const core::Color3 colour = core::Color3::FromRGB(at[0], at[1], at[2]);
					sum += glm::vec3(colour.R, colour.G, colour.B) * Areas[place][side];
					seen += Areas[place][side];
				}
			Answer &answer = Answers[Asked[place].Key];
			answer.Colour = seen > 0.0f ? std::optional(sum / seen) : std::nullopt;
			if (answer.Colour) Latest[Asked[place].Kind] = *answer.Colour;
		}
		SDL_UnmapGPUTransferBuffer(state.Device, Readback);
	}

	void SurfaceMeans::Lose(SDL_GPUDevice *device) {
		if (Fence != nullptr) SDL_ReleaseGPUFence(device, std::exchange(Fence, nullptr));
		Stage = Phase::Free;
	}

	void SurfaceMeans::Release(SDL_GPUDevice *device) {
		Lose(device);
		for (SDL_GPUTexture *&image : Images)
			if (image != nullptr) gpu::ReleaseTexture(device, std::exchange(image, nullptr));
		if (Depth != nullptr) gpu::ReleaseTexture(device, std::exchange(Depth, nullptr));
		if (Readback != nullptr) gpu::ReleaseTransferBuffer(device, std::exchange(Readback, nullptr));
	}
}
