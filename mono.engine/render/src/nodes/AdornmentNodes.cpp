// The `adornments` node: every `SelectionBox`, handle and host line a view
// names, and the balls of the probes it shows, drawn in world space onto the
// finished display image.
//
// **After the tone map and any antialiasing, in place.** An adornment's colour
// is a display colour, so a pass before the tone map would change it and one
// before a temporal pass would leave it ghosting. Drawing onto the image it
// reads means a view with no adornments costs nothing: no copy, no pass.
//
// **The scene depth is sampled rather than attached**, because the display
// image may be an upscaled one and an attachment has to match its target's
// size. Nothing writes depth here.

#include "ProbeOrbs.hpp"
#include "RendererAccess.hpp"
#include "capture/ViewRecording.hpp"
#include "interface/AdornmentBatch.hpp"
#include "pipeline/RenderCounters.hpp"
#include "resources/RowBuffer.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>

#include <glm/mat4x4.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace engine::render {
	namespace {
		// `adornment.vert`'s uniform block.
		struct AdornmentFrame {
			PassClip ViewProjection;
			glm::vec4 Eye;
			glm::vec4 Pull;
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
			RowBuffer Rows;
			uint32_t Count = 0;
			// The `AdornmentGeometry::Revision` the rows hold.
			uint64_t Revision = 0;
		};

		SDL_GPUDevice *Device = nullptr;
		std::vector<Slot> Slots;
		RowStaging Staging;
		TargetPipeline Pipeline;
		bool PipelineTried = false;
		std::vector<AdornmentRecord> Records;
		ProbeOrbs Orbs;

		AdornmentResources() = default;
		AdornmentResources(const AdornmentResources &) = delete;
		AdornmentResources &operator=(const AdornmentResources &) = delete;
		~AdornmentResources() {
			if (Device == nullptr) return;
			for (Slot &slot : Slots)
				slot.Rows.Release(Device);
			Staging.Release(Device);
		}

		// @param image The format of the image the adornments go over.
		bool EnsurePipeline(RendererAccess::Impl &state, SDL_GPUTextureFormat image) {
			if (PipelineTried) return Pipeline != nullptr;
			PipelineTried = true;
			SDL_GPUShader *vertex = state.LoadShader("adornment.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 1, 1);
			SDL_GPUShader *fragment = state.LoadShader("adornment.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 1);
			if (vertex != nullptr && fragment != nullptr) {
				SDL_GPUColorTargetDescription target{};
				target.format = image;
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
				Pipeline = state.Graphics.Create(info);
				if (Pipeline == nullptr) ENGINE_ERROR("adornment pipeline: {}", SDL_GetError());
			}
			state.Graphics.ReleaseShader(vertex);
			state.Graphics.ReleaseShader(fragment);
			return Pipeline != nullptr;
		}

		// Makes one slot's buffer hold `geometry`, uploading only when its
		// revision moved.
		// @return The bytes uploaded, or nothing when the device refused.
		std::optional<uint32_t>
		Upload(SDL_GPUCommandBuffer *command, Slot &slot, const AdornmentGeometry &geometry) {
			if (slot.Revision == geometry.Revision()) return 0;
			ENGINE_PROFILE_CAT("upload adornments", core::ProfileCategory::Render);
			const size_t dropped =
				PackAdornments(geometry.Lines(), geometry.Faces(), geometry.HostFaces(), Records);
			Count(RenderCounter::AdornmentsDropped, dropped);
			const std::span<const std::byte> bytes = std::as_bytes(std::span<const AdornmentRecord>(Records));
			if (!bytes.empty() && !Staging.Upload(Device, command, slot.Rows, bytes, "adornments"))
				return std::nullopt;
			slot.Count = static_cast<uint32_t>(Records.size());
			slot.Revision = geometry.Revision();
			return static_cast<uint32_t>(bytes.size());
		}
	};

	bool ViewRecording::RecordNodeAdornments(const graph::RunContext &context) {
		const AdornmentGeometry *const geometry = Input.Source->Adornments;
		if (context.Reads.empty() || context.Writes.empty()) return false;
		// The image it reads and not the one it writes. They are one image, and asking to
		// write it drops what an idle pass before handed on under this name.
		const Impl::NamedTexture target = GraphTexture(context.Reads.front(), context, false);
		// The display image passes through, drawn on or not.
		Live.SnapshotNodeOutput = target.Texture;
		const bool lined = geometry != nullptr && !geometry->Empty();
		if (!lined && !ProbeOrbs::Any(*Input.Source)) return true;
		if (!target.IsValid()) return false;

		if (!State->Adornments) {
			State->Adornments = std::make_shared<AdornmentResources>();
			State->Adornments->Device = State->Device;
		}
		AdornmentResources &resources = *State->Adornments;
		SDL_GPUSampler *const sampler =
			State->OverlaySampler != nullptr ? State->OverlaySampler : Live.Sampler;
		if (sampler == nullptr) return true;
		const bool orbs = ProbeOrbs::Any(*Input.Source) && resources.Orbs.Ensure(*State, target.Format);
		const bool lines = lined && resources.EnsurePipeline(*State, target.Format);
		if (resources.Slots.size() <= Input.TargetSlot) resources.Slots.resize(Input.TargetSlot + 1);
		AdornmentResources::Slot &slot = resources.Slots[Input.TargetSlot];

		EnterNamedPass(context.Name);
		const std::optional<uint32_t> uploaded =
			lines ? resources.Upload(Live.Command, slot, *geometry) : std::optional<uint32_t>(0);
		if (!uploaded) {
			ENGINE_ERROR("adornments: upload failed: {}", SDL_GetError());
			return false;
		}
		Result.UploadedBytes += *uploaded;
		Count(RenderCounter::AdornmentsUploadBytes, *uploaded);
		const bool drawsLines = lines && slot.Count != 0;
		if (!drawsLines && !orbs) return true;

		const Impl::NamedTexture depth =
			context.Reads.size() > 1 ? GraphTexture(context.Reads[1], context, false) : Impl::NamedTexture{};
		const float width = static_cast<float>(target.Width);
		const float height = static_cast<float>(target.Height);
		const core::Vector3 eye = Input.Viewer.Position;
		const AdornmentFrame frame{
			PassClip::OfScene(Prepared.OutputMatrices.ViewProjection),
			glm::vec4{
				eye.X, eye.Y, eye.Z, 2.0f / (height * std::abs(Prepared.OutputMatrices.Projection[1][1]))
			},
			glm::vec4{Input.Viewer.DistanceScale(), 0.0f, 0.0f, 0.0f},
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
		if (orbs) {
			ProbeOrbFrame orb;
			orb.ViewProjection = frame.ViewProjection;
			orb.Eye = eye;
			orb.Sky = State->Ambient + State->OutdoorAmbient;
			orb.Depth = pass.Depth;
			orb.SceneDepth = depth.IsValid() ? depth.Texture : State->FallbackTexture;
			orb.DepthSampler = sampler;
			Result.DrawCalls +=
				resources.Orbs.Draw(*State, Live.Command, opened, target.Format, *Input.Source, orb);
		}
		if (!drawsLines) {
			SDL_EndGPURenderPass(opened);
			return true;
		}
		State->Graphics.Bind(opened, resources.Pipeline, PackTargetFormats(target.Format));
		SDL_BindGPUVertexStorageBuffers(opened, 0, &slot.Rows.Buffer, 1);
		const SDL_GPUTextureSamplerBinding binding{
			depth.IsValid() ? depth.Texture : State->FallbackTexture, sampler
		};
		SDL_BindGPUFragmentSamplers(opened, 0, &binding, 1);
		SDL_PushGPUVertexUniformData(Live.Command, 0, &frame, sizeof(frame));
		SDL_PushGPUFragmentUniformData(Live.Command, 0, &pass, sizeof(pass));
		SDL_DrawGPUPrimitives(opened, 6, slot.Count, 0, 0);
		SDL_EndGPURenderPass(opened);
		Result.DrawCalls++;
		Count(RenderCounter::AdornmentsRecords, slot.Count);
		return true;
	}
}
