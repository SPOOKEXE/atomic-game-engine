// Roblox `Highlight`s, drawn by the transparent node after its last draw.
//
// Two steps. The mask pass draws every camera row a highlight covers into an
// R8 mask, one `DrawSlots` per highlight with `SecondarySlotMask` picking its
// rows and `highlight-mask.frag` writing its index. Occluded highlights test
// the scene depth and draw first; AlwaysOnTop ones ignore it and draw last, so
// they win where the two overlap. The composite (`highlight.frag`) then lays
// each masked pixel's fill and each nearby unmasked pixel's outline over the
// transparent image. Nothing is drawn, and nothing is allocated, for a view
// with no highlights.

#include "RenderTypes.hpp"
#include "RendererAccess.hpp"
#include "capture/ViewRecording.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/gui/Highlights.hpp>

#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>
#include <vector>

namespace engine::render {
	namespace {
		// `highlight.frag`'s uniform block. Its arrays hold `MAX_HIGHLIGHTS`
		// styles with room to spare, so a mask value is always in range.
		struct HighlightUniforms {
			std::array<glm::vec4, 32> Fill{};
			std::array<glm::vec4, 32> Outline{};
			glm::vec4 Params{};
		};
		static_assert(sizeof(HighlightUniforms) == 1040, "std140 layout of highlight.frag's block");
		static_assert(gui::MAX_HIGHLIGHTS < 32, "a style index plus one must fit the uniform arrays");

		// `highlight-mask.frag`'s second block.
		struct MaskUniforms {
			glm::vec4 Mask{};
		};

		float Linear(float channel) {
			return channel <= 0.04045f ? channel / 12.92f : std::pow((channel + 0.055f) / 1.055f, 2.4f);
		}

		glm::vec4 StyleColour(const core::Color3 &colour, float opacity, bool linear) {
			const float alpha = std::clamp(opacity, 0.0f, 1.0f);
			if (!linear) return {colour.R, colour.G, colour.B, alpha};
			return {Linear(colour.R), Linear(colour.G), Linear(colour.B), alpha};
		}

		// The outline's width in pixels: three at 1080 rows, at least two.
		float OutlineRadius(uint32_t height) {
			return std::clamp(std::round(static_cast<float>(height) / 360.0f), 2.0f, 6.0f);
		}
	}

	// What highlights keep between frames: the mask and the pipelines.
	struct HighlightResources {
		SDL_GPUDevice *Device = nullptr;
		SDL_GPUTexture *Mask = nullptr;
		uint32_t Width = 0;
		uint32_t Height = 0;
		// By `gui::HighlightDepthMode`: Occluded tests depth, AlwaysOnTop does not.
		std::array<SDL_GPUGraphicsPipeline *, 2> Masks{};
		std::array<SDL_GPUGraphicsPipeline *, 2> PackedMasks{};
		bool MasksTried = false;
		// One composite per target format the transparent node has written.
		std::vector<std::pair<SDL_GPUTextureFormat, SDL_GPUGraphicsPipeline *>> Composites;
		// Per slot, whether the highlight being drawn covers it.
		std::vector<uint8_t> Selected;

		HighlightResources() = default;
		HighlightResources(const HighlightResources &) = delete;
		HighlightResources &operator=(const HighlightResources &) = delete;
		~HighlightResources() {
			if (Device == nullptr) return;
			if (Mask != nullptr) gpu::ReleaseTexture(Device, Mask);
			for (SDL_GPUGraphicsPipeline *pipeline : Masks)
				if (pipeline != nullptr) SDL_ReleaseGPUGraphicsPipeline(Device, pipeline);
			for (SDL_GPUGraphicsPipeline *pipeline : PackedMasks)
				if (pipeline != nullptr) SDL_ReleaseGPUGraphicsPipeline(Device, pipeline);
			for (auto &[format, pipeline] : Composites)
				if (pipeline != nullptr) SDL_ReleaseGPUGraphicsPipeline(Device, pipeline);
		}

		// The mask pipelines, from the opaque pipeline's vertex layout and depth
		// format with the shadow vertex stages and an R8 target. Both faces are
		// drawn and the depth is pulled toward the eye a touch, so a surface
		// passes the test against the depth the opaque pass wrote for it.
		bool EnsureMasks(RendererAccess::Impl &state) {
			if (MasksTried) return Masks[0] && Masks[1] && PackedMasks[0] && PackedMasks[1];
			MasksTried = true;
			SDL_GPUShader *vertex = state.LoadShader("shadow.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 1, 6);
			SDL_GPUShader *packedVertex =
				state.LoadShader("packed-shadow.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 2, 5);
			SDL_GPUShader *fragment =
				state.LoadShader("highlight-mask.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 2);
			if (vertex != nullptr && packedVertex != nullptr && fragment != nullptr) {
				SDL_GPUColorTargetDescription target{};
				target.format = SDL_GPU_TEXTUREFORMAT_R8_UNORM;
				SDL_GPUGraphicsPipelineCreateInfo info = state.VariantOpaqueInfo;
				info.vertex_shader = vertex;
				info.fragment_shader = fragment;
				info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
				info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
				info.rasterizer_state.enable_depth_bias = true;
				info.rasterizer_state.depth_bias_constant_factor = -4.0f;
				info.rasterizer_state.depth_bias_slope_factor = -1.0f;
				info.depth_stencil_state.enable_depth_write = false;
				info.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
				info.target_info.color_target_descriptions = &target;
				info.target_info.num_color_targets = 1;
				for (size_t mode = 0; mode < Masks.size(); ++mode) {
					info.depth_stencil_state.enable_depth_test =
						mode == static_cast<size_t>(gui::HighlightDepthMode::Occluded);
					info.vertex_shader = vertex;
					info.vertex_input_state = state.VariantOpaqueInfo.vertex_input_state;
					Masks[mode] = SDL_CreateGPUGraphicsPipeline(state.Device, &info);
					info.vertex_shader = packedVertex;
					info.vertex_input_state = SDL_GPUVertexInputState{};
					PackedMasks[mode] = SDL_CreateGPUGraphicsPipeline(state.Device, &info);
					if (Masks[mode] == nullptr || PackedMasks[mode] == nullptr)
						ENGINE_ERROR("highlight mask pipeline: {}", SDL_GetError());
				}
			}
			if (vertex != nullptr) SDL_ReleaseGPUShader(state.Device, vertex);
			if (packedVertex != nullptr) SDL_ReleaseGPUShader(state.Device, packedVertex);
			if (fragment != nullptr) SDL_ReleaseGPUShader(state.Device, fragment);
			state.HighlightMaskPipelines = Masks;
			state.PackedHighlightMaskPipelines = PackedMasks;
			return Masks[0] && Masks[1] && PackedMasks[0] && PackedMasks[1];
		}

		// The composite for one target format, built the first time it is asked for.
		SDL_GPUGraphicsPipeline *CompositeFor(RendererAccess::Impl &state, SDL_GPUTextureFormat format) {
			for (const auto &[known, pipeline] : Composites)
				if (known == format) return pipeline;
			SDL_GPUGraphicsPipeline *pipeline = nullptr;
			SDL_GPUShader *vertex = state.LoadShader("overlay.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 0);
			SDL_GPUShader *fragment = state.LoadShader("highlight.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 1);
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
				info.target_info.color_target_descriptions = &target;
				info.target_info.num_color_targets = 1;
				pipeline = SDL_CreateGPUGraphicsPipeline(state.Device, &info);
				if (pipeline == nullptr) ENGINE_ERROR("highlight composite pipeline: {}", SDL_GetError());
			}
			if (vertex != nullptr) SDL_ReleaseGPUShader(state.Device, vertex);
			if (fragment != nullptr) SDL_ReleaseGPUShader(state.Device, fragment);
			Composites.emplace_back(format, pipeline);
			return pipeline;
		}

		bool EnsureMask(uint32_t width, uint32_t height) {
			if (Mask != nullptr && Width == width && Height == height) return true;
			if (Mask != nullptr) gpu::ReleaseTexture(Device, Mask);
			SDL_GPUTextureCreateInfo info{};
			info.type = SDL_GPU_TEXTURETYPE_2D;
			info.format = SDL_GPU_TEXTUREFORMAT_R8_UNORM;
			info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
			info.width = width;
			info.height = height;
			info.layer_count_or_depth = 1;
			info.num_levels = 1;
			Mask = gpu::CreateTexture(Device, &info);
			Width = Mask != nullptr ? width : 0;
			Height = Mask != nullptr ? height : 0;
			return Mask != nullptr;
		}
	};

	bool ViewRecording::RecordHighlights(const Impl::NamedTexture &target, SDL_GPUTexture *depth) {
		const View &view = *Input.Source;
		const size_t styleCount = std::min(view.Highlights.size(), gui::MAX_HIGHLIGHTS);
		const uint32_t cameraCount = static_cast<uint32_t>(Prepared.OpaqueCount) + Prepared.TransparentCount;
		if (styleCount == 0 || view.HighlightSources.empty() || !Prepared.HaveInstances || cameraCount == 0 ||
			!target.IsValid() || depth == nullptr)
			return true;
		ENGINE_PROFILE_CAT("highlights", core::ProfileCategory::Render);
		if (!State->Highlights) {
			State->Highlights = std::make_shared<HighlightResources>();
			State->Highlights->Device = State->Device;
		}
		HighlightResources &resources = *State->Highlights;
		SDL_GPUGraphicsPipeline *const composite = resources.CompositeFor(*State, target.Format);
		if (!resources.EnsureMasks(*State) || composite == nullptr) return true;
		if (!resources.EnsureMask(target.Width, target.Height)) {
			ENGINE_ERROR("highlights: could not allocate a {}x{} mask", target.Width, target.Height);
			return true;
		}

		// Which highlight covers each camera row, or none. A source naming no
		// world names this view's, which is the world a row without a
		// `SourceWorld` came from.
		const core::Name viewWorld = view.WorldName;
		const std::span<const gui::HighlightSource> sources = view.HighlightSources;
		const auto find = [&](core::Name world, uint64_t source) -> const gui::HighlightSource * {
			const auto at = std::lower_bound(
				sources.begin(),
				sources.end(),
				std::pair{world.Id(), source},
				[](const gui::HighlightSource &row, const std::pair<uint32_t, uint64_t> &key) {
					return std::pair{row.World.Id(), row.Source} < key;
				}
			);
			return at != sources.end() && at->World == world && at->Source == source ? &*at : nullptr;
		};
		std::array<uint32_t, gui::MAX_HIGHLIGHTS> rowsPerStyle{};
		std::vector<uint8_t> &styleOfSlot = resources.Selected;
		styleOfSlot.assign(State->SlotMesh.size(), 0);
		for (uint32_t index = 0; index < cameraCount; ++index) {
			const uint32_t slot = Prepared.SceneCount + index;
			if (slot >= styleOfSlot.size() || index >= State->DrawOrder.size()) break;
			const uint32_t row = State->DrawOrder[index];
			if (row >= State->SceneInstances.size()) continue;
			const scene::DrawInstance &instance = State->SceneInstances[row];
			const core::Name world = instance.SourceWorld.IsValid() ? instance.SourceWorld : viewWorld;
			const gui::HighlightSource *found = find(world, instance.Source);
			if (found == nullptr && world == viewWorld) found = find(core::Name{}, instance.Source);
			if (found == nullptr || found->Highlight >= styleCount) continue;
			styleOfSlot[slot] = static_cast<uint8_t>(found->Highlight + 1);
			rowsPerStyle[found->Highlight]++;
		}
		if (std::all_of(rowsPerStyle.begin(), rowsPerStyle.end(), [](uint32_t rows) { return rows == 0; }))
			return true;

		SDL_GPUColorTargetInfo mask{};
		mask.texture = resources.Mask;
		mask.load_op = SDL_GPU_LOADOP_CLEAR;
		mask.store_op = SDL_GPU_STOREOP_STORE;
		mask.clear_color = SDL_FColor{0.0f, 0.0f, 0.0f, 0.0f};
		SDL_GPUDepthStencilTargetInfo sceneDepth{};
		sceneDepth.texture = depth;
		sceneDepth.load_op = SDL_GPU_LOADOP_LOAD;
		sceneDepth.store_op = SDL_GPU_STOREOP_STORE;
		sceneDepth.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
		sceneDepth.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
		SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(Live.Command, &mask, 1, &sceneDepth);
		if (pass == nullptr) return false;
		const SDL_GPUViewport viewport{
			0.0f,
			0.0f,
			static_cast<float>(Prepared.SceneWidth),
			static_cast<float>(Prepared.SceneHeight),
			0.0f,
			1.0f
		};
		const SDL_Rect scissor{
			0, 0, static_cast<int>(Prepared.SceneWidth), static_cast<int>(Prepared.SceneHeight)
		};
		SDL_SetGPUViewport(pass, &viewport);
		SDL_SetGPUScissor(pass, &scissor);
		SDL_PushGPUVertexUniformData(
			Live.Command, 0, &Prepared.Matrices.ViewProjection, sizeof(Prepared.Matrices.ViewProjection)
		);
		std::vector<uint8_t> selected(styleOfSlot.size(), 0);
		const auto drawStyles = [&](gui::HighlightDepthMode mode) {
			State->BindPipeline(
				pass, resources.Masks[static_cast<size_t>(mode)], Impl::PipelineFamily::Other
			);
			State->BindInstanceBuffers(pass);
			const SDL_GPUBufferBinding indexBinding{State->Meshes.Indices(), 0};
			SDL_BindGPUIndexBuffer(pass, &indexBinding, SDL_GPU_INDEXELEMENTSIZE_32BIT);
			for (size_t style = 0; style < styleCount; ++style) {
				if (rowsPerStyle[style] == 0 || view.Highlights[style].DepthMode != mode) continue;
				for (size_t slot = 0; slot < selected.size(); ++slot)
					selected[slot] = styleOfSlot[slot] == style + 1 ? 1 : 0;
				const MaskUniforms uniforms{{static_cast<float>(style + 1) / 255.0f, 0.0f, 0.0f, 0.0f}};
				SDL_PushGPUFragmentUniformData(Live.Command, 1, &uniforms, sizeof(uniforms));
				State->SecondarySlotMask = selected;
				Result.DrawCalls += State->DrawSlots(
					Live.Command,
					pass,
					Prepared.SceneCount,
					cameraCount,
					nullptr,
					nullptr,
					nullptr,
					nullptr,
					nullptr,
					0,
					Result.Triangles,
					nullptr,
					Impl::SlotSelection::All,
					Impl::VisibilityPass::Secondary,
					Prepared.Pipeline->Name
				);
				State->SecondarySlotMask = {};
			}
		};
		drawStyles(gui::HighlightDepthMode::Occluded);
		drawStyles(gui::HighlightDepthMode::AlwaysOnTop);
		SDL_EndGPURenderPass(pass);

		const bool linear = target.Format == SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
		HighlightUniforms uniforms;
		for (size_t style = 0; style < styleCount; ++style) {
			const gui::HighlightStyle &row = view.Highlights[style];
			uniforms.Fill[style] = StyleColour(row.FillColor, row.FillOpacity, linear);
			uniforms.Outline[style] = StyleColour(row.OutlineColor, row.OutlineOpacity, linear);
		}
		uniforms.Params = {
			OutlineRadius(Prepared.SceneHeight),
			static_cast<float>(Prepared.SceneWidth),
			static_cast<float>(Prepared.SceneHeight),
			0.0f
		};
		SDL_GPUColorTargetInfo colour{};
		colour.texture = target.Texture;
		colour.load_op = SDL_GPU_LOADOP_LOAD;
		colour.store_op = SDL_GPU_STOREOP_STORE;
		pass = SDL_BeginGPURenderPass(Live.Command, &colour, 1, nullptr);
		if (pass == nullptr) return false;
		SDL_SetGPUViewport(pass, &viewport);
		SDL_SetGPUScissor(pass, &scissor);
		SDL_BindGPUGraphicsPipeline(pass, composite);
		const SDL_GPUTextureSamplerBinding binding{
			resources.Mask, State->OverlaySampler != nullptr ? State->OverlaySampler : Live.Sampler
		};
		SDL_BindGPUFragmentSamplers(pass, 0, &binding, 1);
		SDL_PushGPUFragmentUniformData(Live.Command, 0, &uniforms, sizeof(uniforms));
		SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
		SDL_EndGPURenderPass(pass);
		Result.DrawCalls += 1;
		core::Metrics::Count("render.highlights.styles", styleCount);
		return true;
	}
}
